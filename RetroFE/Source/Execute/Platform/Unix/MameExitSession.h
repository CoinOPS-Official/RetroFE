#pragma once

#ifndef WIN32
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// A private directory and per-launch nonce keep an old game's notification from
// releasing a new foreground session. Nothing in the shared artwork/ROM tree is
// used as an acknowledgement.
struct MameExitSession {
    std::filesystem::path directory;
    std::string token;

    static std::shared_ptr<MameExitSession> create() {
        std::string pattern = "/tmp/retrofe-mame-exit-XXXXXX";
        std::vector<char> name(pattern.begin(), pattern.end());
        name.push_back('\0');
        if (!mkdtemp(name.data())) return {};
        auto session = std::make_shared<MameExitSession>();
        session->directory = name.data();
        unsigned char bytes[16];
        std::ifstream random("/dev/urandom", std::ios::binary);
        if (!random.read(reinterpret_cast<char*>(bytes), sizeof(bytes))) return {};
        constexpr char hex[] = "0123456789abcdef";
        for (auto b : bytes) {
            session->token += hex[b >> 4];
            session->token += hex[b & 15];
        }
        return session;
    }

    pid_t markerPid(const char* name, pid_t expectedGroup) const {
        // MAME writes ready before saving; the session wrapper writes foreground
        // only after Sway has successfully returned to the frontend workspace.
        const auto path = directory / name;
        struct stat info {};
        if (lstat(path.c_str(), &info) || !S_ISREG(info.st_mode) ||
            info.st_uid != getuid() || info.st_size > 256) return -1;
        std::ifstream file(path);
        std::string version, nonce, extra;
        long child = 0, group = 0;
        if (!(file >> version >> nonce >> child >> group) || (file >> extra)) return -1;
        if (version != "1" || nonce != token || child <= 1 || group != expectedGroup ||
            getpgid(static_cast<pid_t>(child)) != expectedGroup) return -1;
        return static_cast<pid_t>(child);
    }

    bool ready(pid_t group) const { return markerPid("foreground", group) > 1; }
    pid_t nativePid(pid_t group) const { return markerPid("running", group); }

    ~MameExitSession() {
        if (!directory.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(directory, ec);
        }
    }
};

// Ownership survives the short-lived process-manager object. The worker only
// supervises/reaps processes: MAME continues doing its own normal synchronous
// NVRAM save. No SDL or application objects are touched by this worker.
class MameSaveSupervisor {
public:
    using Logger = std::function<void(bool, const std::string&)>;
    struct Limits {
        std::chrono::milliseconds save{120000};
        std::chrono::milliseconds term{5000};
        std::chrono::milliseconds kill{2000};
    };

    ~MameSaveSupervisor() { finish(); }

    bool readyToCollect() const {
        return !pending_.valid() ||
            pending_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
    }

    bool finish(const std::function<void()>& tick = {}) {
        if (pending_.valid()) {
            while (pending_.wait_for(std::chrono::milliseconds(33)) != std::future_status::ready)
                if (tick) tick();
            if (!pending_.get()) return false;
            group_ = -1;
            session_.reset();
        }
        // SIGKILL cannot immediately release a process stuck in kernel I/O.
        // Keep rejecting a new MAME launch until that group has really gone.
        if (group_ > 1 && groupAlive(group_)) return false;
        group_ = -1;
        session_.reset();
        return true;
    }

    bool adopt(pid_t leader, pid_t group, std::shared_ptr<MameExitSession> session,
               Logger log, Limits limits) {
        if (pending_.valid() || group_ > 1) return false;
        group_ = group;
        session_ = std::move(session);
        pending_ = std::async(std::launch::async, [leader, group, log, limits]() {
            using Clock = std::chrono::steady_clock;
            auto deadline = Clock::now() + limits.save;
            int escalation = 0;
            bool leaderReaped = false;
            for (;;) {
                int status = 0;
                for (;;) {
                    const pid_t reaped = waitpid(-group, &status, WNOHANG);
                    if (reaped > 0) {
                        if (reaped == leader) {
                            leaderReaped = true;
                            const int code = WIFEXITED(status) ? WEXITSTATUS(status) :
                                WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
                            log(code != 0, "MAME saving launcher reaped, exit=" + std::to_string(code));
                        }
                        continue;
                    }
                    if (reaped < 0 && errno == ECHILD) leaderReaped = true;
                    break;
                }
                if (leaderReaped && !groupAlive(group)) {
                    log(false, "MAME background save finished; process group is gone.");
                    return true;
                }
                if (Clock::now() >= deadline) {
                    if (escalation == 2) {
                        log(true, "MAME group remains after SIGKILL; further MAME launches are blocked.");
                        return false;
                    }
                    const int sig = escalation == 0 ? SIGTERM : SIGKILL;
                    log(true, escalation == 0 ? "MAME save exceeded its grace period; sending SIGTERM." :
                        "MAME save did not stop; sending SIGKILL (save may be incomplete).");
                    kill(-group, sig);
                    deadline = Clock::now() + (escalation == 0 ? limits.term : limits.kill);
                    ++escalation;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
        });
        return true;
    }

private:
    static bool groupAlive(pid_t group) {
        return kill(-group, 0) == 0 || errno == EPERM;
    }
    pid_t group_ = -1;
    std::shared_ptr<MameExitSession> session_;
    std::future<bool> pending_;
};
#endif
