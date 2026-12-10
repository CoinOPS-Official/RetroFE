#include "../Execute/Platform/Unix/UnixProcessManager.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main(int argc, char** argv) {
    // Optional integration probe uses the same process manager against a real
    // MAME/session wrapper. Fixtures and arguments are supplied by the caller.
    if (argc == 5 && std::string(argv[1]) == "--probe") {
        UnixProcessManager process;
        if (!process.launch(argv[2], argv[3], argv[4])) return 2;
        const auto start = Clock::now();
        auto quit = [start]() {
            return std::getenv("RETROFE_TEST_QUIT_COMBO") &&
                Clock::now() - start > std::chrono::seconds(2);
        };
        auto result = process.wait(30, quit, {});
        if (result == WaitResult::UserInput) process.terminate();
        else if (result == WaitResult::Timeout || result == WaitResult::Error) return 3;
        std::cout << "FRONTEND_RESUMED " << int(result) << std::endl;
        if (!UnixProcessManager::finishPendingMameSaves()) return 4;
        std::cout << "SAVE_FINISHED" << std::endl;
        return 0;
    }
    auto fixture = MameExitSession::create();
    check(bool(fixture), "private fixture directory");
    const auto root = fixture->directory;
    const auto script = root / "mame-test.sh";
    const auto python = root / "helper.py";
    std::ofstream(python) << R"PY(import os, pathlib, sys, time, signal
p = pathlib.Path.cwd()
mode = sys.argv[1]
pid = os.getpid()
(p/'pid').write_text(str(pid))
(p/'started').write_text('started')
channel = pathlib.Path(os.environ['RETROFE_MAME_EXIT_DIR'])
token = os.environ['RETROFE_MAME_EXIT_TOKEN']
quit_requested = False
def terminate(sig, frame):
    global quit_requested
    quit_requested = True
signal.signal(signal.SIGTERM, terminate)
if mode == 'quit':
    (channel/'running').write_text('1\n'+token+'\n'+str(pid)+'\n'+str(os.getpgrp())+'\n')
if mode == 'quit':
    while not quit_requested: time.sleep(.01)
else:
    time.sleep(.1)
if mode != 'legacy':
    payload = '1\n'+('wrong' if mode == 'stale' else token)+'\n'+str(pid)+'\n'+str(os.getpgrp())+'\n'
    target = channel/('ready' if mode == 'ready-only' else 'foreground')
    temporary = channel/'test.tmp'
    temporary.write_text(payload)
    temporary.replace(target)
time.sleep(2 if mode == 'slow' else .65)
(p/'saved').write_text('saved')
)PY";
    std::ofstream(script) << "#!/bin/sh\nexec python3 '" << python.string() << "' \"$1\"\n";
    fs::permissions(script, fs::perms::owner_all);
    try {
        int passed = 0;
        for (const auto* mode : {"natural", "quit", "legacy", "stale", "ready-only"}) {
            const auto dir = root / mode;
            fs::create_directories(dir);
            {
                UnixProcessManager process;
                check(process.launch(script.string(), mode, dir.string()), "launch fixture");
                auto start = Clock::now();
                auto input = [start, mode]() {
                    return std::string(mode) == "quit" && Clock::now() - start > std::chrono::milliseconds(150);
                };
                auto result = process.wait(5, input, {});
                if (std::string(mode) == "quit") {
                    check(result == WaitResult::UserInput, "quit input delivered");
                    process.terminate();
                }
                else if (std::string(mode) == "natural") {
                    check(result == WaitResult::ForegroundReleased, "normal exit foreground release");
                }
                else {
                    check(result == WaitResult::ProcessExit, "legacy/stale/unconfirmed signals cannot release foreground");
                }
                if (std::string(mode) == "natural" || std::string(mode) == "quit") {
                    check(!fs::exists(dir / "saved"), "frontend resumes before saving completes");
                    int code;
                    check(!process.tryGetExitCode(code), "foreground release is not reported as completed process");
                }
            } // Destruction must not terminate the transferred child.
            int ticks = 0;
            check(UnixProcessManager::finishPendingMameSaves([&]() { ++ticks; }), "save drain succeeds");
            check(fs::exists(dir / "saved"), "saving child survived process-manager destruction");
            if (std::string(mode) == "natural" || std::string(mode) == "quit")
                check(ticks > 0, "save wait continues pumping caller callback");
            pid_t child;
            std::ifstream(dir / "pid") >> child;
            int status;
            check(waitpid(child, &status, WNOHANG) == -1 && errno == ECHILD, "child was reaped");
            ++passed;
        }
        // A subsequent MAME launch must wait, even when called outside Launcher.
        auto first = root / "first";
        auto second = root / "second";
        fs::create_directories(first);
        fs::create_directories(second);
        UnixProcessManager a, b;
        a.setMameGameKey("same-game");
        b.setMameGameKey("same-game");
        check(a.launch(script.string(), "natural", first.string()), "first launch");
        check(a.wait(5, {}, {}) == WaitResult::ForegroundReleased, "first handoff");
        check(!fs::exists(first / "saved"), "first is still saving");
        check(b.launch(script.string(), "legacy", second.string()), "second launch");
        check(fs::exists(first / "saved"), "second launch was gated by first save completion");
        check(b.wait(5, {}, {}) == WaitResult::ProcessExit, "second completion");
        ++passed;

        const auto otherA = root / "other-a", otherB = root / "other-b";
        fs::create_directories(otherA);
        fs::create_directories(otherB);
        UnixProcessManager c, d;
        c.setMameGameKey("game-a");
        d.setMameGameKey("game-b");
        check(c.launch(script.string(), "slow", otherA.string()), "different first launch");
        check(c.wait(5, {}, {}) == WaitResult::ForegroundReleased, "different first handoff");
        check(d.launch(script.string(), "natural", otherB.string()), "different second launch");
        check(!fs::exists(otherA / "saved"), "different game is allowed while first is saving");
        check(d.wait(5, {}, {}) == WaitResult::ForegroundReleased, "different second handoff");
        check(UnixProcessManager::finishPendingMameSaves(), "shutdown drains both games");
        check(fs::exists(otherA / "saved") && fs::exists(otherB / "saved"), "both games finished saving");
        ++passed;

        // Invalid process-group identity is rejected even with the correct nonce.
        auto identity = MameExitSession::create();
        std::ofstream(identity->directory / "foreground") << "1\n" << identity->token << '\n'
            << getpid() << '\n' << getpgrp() + 1 << '\n';
        check(!identity->ready(getpgrp()), "wrong group rejected");
        fs::remove(identity->directory / "foreground");
        fs::create_symlink(script, identity->directory / "foreground");
        check(!identity->ready(getpgrp()), "symlink acknowledgement rejected");
        ++passed;

        // A nonresponsive finishing child is bounded and reaped after escalation.
        int pipefd[2];
        check(pipe(pipefd) == 0, "pipe");
        const pid_t stubborn = fork();
        check(stubborn >= 0, "fork");
        if (stubborn == 0) {
            close(pipefd[0]);
            setsid();
            signal(SIGTERM, SIG_IGN);
            char byte = 1;
            (void)!write(pipefd[1], &byte, 1);
            close(pipefd[1]);
            for (;;) pause();
        }
        close(pipefd[1]);
        char byte;
        check(read(pipefd[0], &byte, 1) == 1, "child ready");
        close(pipefd[0]);
        MameSaveSupervisor supervisor;
        int escalations = 0;
        MameSaveSupervisor::Limits limits{std::chrono::milliseconds(50),
            std::chrono::milliseconds(50), std::chrono::milliseconds(1000)};
        check(supervisor.adopt(stubborn, stubborn, {}, [&](bool error, const std::string&) {
            if (error) ++escalations;
        }, limits), "adopt finishing group");
        check(!supervisor.adopt(stubborn, stubborn, {}, {}, limits), "duplicate adoption rejected");
        check(supervisor.finish(), "bounded timeout completes");
        check(escalations >= 2, "timeout escalation logged");
        ++passed;
        std::cout << "PASS: " << passed << " MAME handoff lifecycle scenarios\n";
    }
    catch (const std::exception& e) {
        UnixProcessManager::finishPendingMameSaves();
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
