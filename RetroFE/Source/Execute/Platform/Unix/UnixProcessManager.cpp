/* This file is part of RetroFE.
 *
 * RetroFE is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * RetroFE is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with RetroFE.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef WIN32
#include "UnixProcessManager.h"

#include <unistd.h>     // For fork, execvp, chdir, getpid
#include <sys/wait.h>   // For waitpid
#include <signal.h>     // For kill
#include <sstream>
#include <iomanip>      // For std::quoted
#include <thread>       // For std::this_thread::sleep_for
#include <vector>
#include <wordexp.h> // For robust shell-like word expansion
#include <fcntl.h> // For open, O_WRONLY
#include <cstring> // For strerror
#include <cerrno>  // For errno
#include <cstdlib> // For getenv
#include <array>
#include <map>

#include "../../../Database/Configuration.h"
#include "../../../Utility/Log.h"
#include "../../../Utility/Utils.h"
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

 // --- Helper for wordexp RAII ---
struct WordExpWrapper {
    wordexp_t p;
    WordExpWrapper() { p.we_wordc = 0; }
    ~WordExpWrapper() { if (p.we_wordc > 0) wordfree(&p); }
};

namespace {
struct XdgEnvironmentMapping {
    const char* hostName;
    const char* targetName;
};

constexpr std::array<XdgEnvironmentMapping, 4> hostXdgMappings{{
    { "HOST_XDG_CONFIG_HOME", "XDG_CONFIG_HOME" },
    { "HOST_XDG_DATA_HOME",   "XDG_DATA_HOME" },
    { "HOST_XDG_CACHE_HOME",  "XDG_CACHE_HOME" },
    { "HOST_XDG_STATE_HOME",  "XDG_STATE_HOME" },
}};

constexpr std::array<const char*, 21> appImageDiagnosticEnvironment{{
    "DISPLAY",
    "WAYLAND_DISPLAY",
    "XDG_RUNTIME_DIR",
    "XAUTHORITY",
    "PULSE_SERVER",
    "PIPEWIRE_REMOTE",
    "DBUS_SESSION_BUS_ADDRESS",
    "SDL_VIDEO_DRIVER",
    "SDL_VIDEODRIVER", // Also sanitize the environment for SDL2 child processes.
    "GAMESCOPE_WAYLAND_DISPLAY",
    "SteamAppId",
    "SteamGameId",
    "STEAM_RUNTIME",
    "STEAM_COMPAT_CLIENT_INSTALL_PATH",
    "STEAM_COMPAT_DATA_PATH",
    "LD_LIBRARY_PATH",
    "LD_PRELOAD",
    "HOST_XDG_CONFIG_HOME",
    "HOST_XDG_DATA_HOME",
    "HOST_XDG_CACHE_HOME",
    "HOST_XDG_STATE_HOME",
}};

std::string appImageDiagnosticLogPath() {
    return Utils::combinePath(Configuration::absolutePath, "appimage-launch.log");
}

void logAppImageDiagnosticEnvironment() {
    for (const char* variable : appImageDiagnosticEnvironment) {
        const char* value = std::getenv(variable);
        LOG_INFO("ProcessManager",
            std::string("AppImage environment: ") + variable + "=" +
            (value != nullptr ? value : "<unset>"));
    }
}

bool shouldUseFlatpakHostSpawn(const std::string& executable) {
#if defined(__linux__)
    const bool runningInFlatpak =
        std::getenv("FLATPAK_ID") != nullptr ||
        access("/.flatpak-info", F_OK) == 0;

    if (!runningInFlatpak) {
        return false;
    }

    return Utils::toLower(fs::path(executable).extension().string()) == ".appimage";
#else
    (void)executable;
    return false;
#endif
}

std::vector<std::string> prepareCommand(const WordExpWrapper& expanded,
    const std::string& currentDirectory,
    bool useFlatpakHostSpawn) {
    std::vector<std::string> command;

    if (useFlatpakHostSpawn) {
        command.emplace_back("flatpak-spawn");
        command.emplace_back("--host");
        command.emplace_back("--watch-bus");
        if (!currentDirectory.empty()) {
            command.emplace_back("--directory=" + currentDirectory);
        }

        std::vector<std::string> variablesToUnset{ "FLATPAK_ID" };
        for (const XdgEnvironmentMapping& mapping : hostXdgMappings) {
            const char* hostValue = std::getenv(mapping.hostName);
            if (hostValue != nullptr && *hostValue != '\0') {
                command.emplace_back(
                    std::string("--env=") + mapping.targetName + "=" + hostValue);
            }
            else {
                // An empty XDG variable is not equivalent to an unset one.
                // Remove the sandbox value so the host application uses its
                // standard HOME-relative fallback.
                variablesToUnset.emplace_back(mapping.targetName);
            }
        }

        // flatpak-spawn has no per-variable unset option. Host /usr/bin/env
        // removes only the Flatpak identity and XDG values which have no host
        // equivalent, then execs the AppImage without adding a lasting proxy.
        command.emplace_back("/usr/bin/env");
        for (const std::string& variable : variablesToUnset) {
            command.emplace_back("-u");
            command.emplace_back(variable);
        }
        command.emplace_back("--");
        command.emplace_back(expanded.p.we_wordv[0]);

        // wordexp entry zero is the original executable. Preserve its existing
        // expansion as the host AppImage path, followed by its arguments.
        for (std::size_t i = 1; i < expanded.p.we_wordc; ++i) {
            command.emplace_back(expanded.p.we_wordv[i]);
        }
    }
    else {
        for (std::size_t i = 0; i < expanded.p.we_wordc; ++i) {
            command.emplace_back(expanded.p.we_wordv[i]);
        }
    }

    return command;
}

std::vector<char*> makeArgv(std::vector<std::string>& command) {
    std::vector<char*> argv;
    argv.reserve(command.size() + 1);
    for (std::string& value : command) {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);
    return argv;
}
}

bool UnixProcessManager::isMameExeName(const std::string& exeName) {
    std::string lowerName = Utils::toLower(exeName);
    return (lowerName.rfind("mame", 0) == 0); // starts with "mame"
}

namespace {
using MameSaves = std::map<std::string, std::unique_ptr<MameSaveSupervisor>>;
MameSaves& mameSaveSupervisors() {
    static MameSaves supervisors;
    return supervisors;
}
void collectMameSaves() {
    auto& saves = mameSaveSupervisors();
    for (auto it = saves.begin(); it != saves.end();) {
        if (it->second->readyToCollect() && it->second->finish()) it = saves.erase(it);
        else ++it;
    }
}
}

bool UnixProcessManager::finishPendingMameSaves(const FrameTickCallback& tick, const std::string& gameKey) {
    collectMameSaves();
    auto& saves = mameSaveSupervisors();
    bool finished = true;
    for (auto it = saves.begin(); it != saves.end();) {
        if (!gameKey.empty() && it->first != gameKey) { ++it; continue; }
        if (it->second->finish(tick)) it = saves.erase(it);
        else { finished = false; ++it; }
    }
    return finished;
}

bool UnixProcessManager::releaseMameForeground() {
    if (!mameExitSession_ || pid_ <= 0 || !mameExitSession_->ready(pgid_)) return false;
    auto logger = [key = mameGameKey_](bool error, const std::string& message) {
        if (error) { LOG_ERROR("ProcessManager", key + ": " + message); }
        else { LOG_INFO("ProcessManager", key + ": " + message); }
    };
    collectMameSaves();
    auto& saves = mameSaveSupervisors();
    if (saves.contains(mameGameKey_)) return false;
    auto supervisor = std::make_unique<MameSaveSupervisor>();
    if (!supervisor->adopt(pid_, pgid_, mameExitSession_, logger, {})) return false;
    saves.emplace(mameGameKey_, std::move(supervisor));
    LOG_INFO("ProcessManager", "MAME released foreground; retaining process group " +
        std::to_string(pgid_) + " until saving finishes.");
    mameExitSession_.reset();
    pid_ = -1;
    pgid_ = -1;
    return true;
}

UnixProcessManager::UnixProcessManager() {
    LOG_INFO("ProcessManager", "UnixProcessManager created.");
    lastExitCode_ = -1;
}

UnixProcessManager::~UnixProcessManager() {
    // Ensure any lingering child process is dealt with, though it should be handled by terminate() or wait().
    if (isRunning()) {
        LOG_WARNING("ProcessManager", "UnixProcessManager destroyed while process " + std::to_string(pid_) + " was still running. Terminating.");
        terminate();
    }
}

// --- Public Interface Implementation ---

bool UnixProcessManager::simpleLaunch(const std::string& executable, const std::string& args, const std::string& currentDirectory) {
    const bool useFlatpakHostSpawn = shouldUseFlatpakHostSpawn(executable);

    pid_t pid = fork();
    if (pid == 0) { // Child process
        // Detach from the parent's session completely.
        if (setsid() == -1) {
            perror("simpleLaunch: setsid failed");
            _exit(EXIT_FAILURE);
        }

        // Host launches use flatpak-spawn --directory, so the working
        // directory does not also need to exist inside the sandbox.
        if (!useFlatpakHostSpawn && !currentDirectory.empty()) {
            if (chdir(currentDirectory.c_str()) != 0) {
                perror("simpleLaunch: chdir failed");
                _exit(EXIT_FAILURE);
            }
        }

        std::string quotedExecutable = "\"" + executable + "\"";
        std::string commandLine = quotedExecutable + " " + args;
        WordExpWrapper we;
        if (wordexp(commandLine.c_str(), &we.p, WRDE_NOCMD) != 0) {
            _exit(EXIT_FAILURE);
        }

        std::vector<std::string> command = prepareCommand(we, currentDirectory, useFlatpakHostSpawn);
        std::vector<char*> commandArgv = makeArgv(command);
        execvp(commandArgv[0], commandArgv.data());
        perror("simpleLaunch: execvp failed");
        _exit(EXIT_FAILURE);
    }
    else if (pid < 0) { // Fork failed
        LOG_ERROR("ProcessManager", "simpleLaunch fork failed.");
        return false;
    }
    // Parent process: success, do nothing and return.
    return true;
}

bool UnixProcessManager::launch(const std::string& executable,
    const std::string& args,
    const std::string& currentDirectory) {
    LOG_INFO("ProcessManager", "Attempting to launch: " + executable);
    if (!args.empty()) {
        LOG_INFO("ProcessManager", "           Arguments: " + args);
    }
    if (!currentDirectory.empty()) {
        LOG_INFO("ProcessManager", "     Working directory: " + currentDirectory);
    }

    // Store executable base name and working directory for use in terminate()
    executableName_ = fs::path(executable).filename().string();
    workingDirectory_ = currentDirectory;
    usingFlatpakHostSpawn_ = shouldUseFlatpakHostSpawn(executable);

    mameExitSession_.reset();
    if (isMameExeName(executableName_) && !usingFlatpakHostSpawn_) {
        if (mameGameKey_.empty()) mameGameKey_ = workingDirectory_ + "\n" + args;
        if (!finishPendingMameSaves({}, mameGameKey_)) {
            LOG_ERROR("ProcessManager", "Previous MAME process group still exists; refusing overlapping launch.");
            return false;
        }
        mameExitSession_ = MameExitSession::create();
        if (!mameExitSession_) {
            LOG_WARNING("ProcessManager", "Cannot create MAME exit channel; using synchronous exit.");
        }
    }

    if (usingFlatpakHostSpawn_) {
        LOG_INFO("ProcessManager", "Flatpak AppImage detected; launching on host via flatpak-spawn.");
        LOG_INFO("ProcessManager",
            "AppImage stdout/stderr will be captured at: " +
            appImageDiagnosticLogPath());
        logAppImageDiagnosticEnvironment();
    }

    // Build argv via wordexp (blocks command substitution)
    std::string quotedExecutable = "\"" + executable + "\"";
    std::string commandLine = quotedExecutable + " " + args;
    WordExpWrapper we;
    if (wordexp(commandLine.c_str(), &we.p, WRDE_NOCMD) != 0) {
        LOG_ERROR("ProcessManager", "Failed to parse command line: " + commandLine);
        return false;
    }

    std::vector<std::string> command = prepareCommand(we, currentDirectory, usingFlatpakHostSpawn_);
    std::vector<char*> commandArgv = makeArgv(command);

    // Pipe for exec result: child writes errno on failure; on success CLOEXEC closes it.
    int fds[2];
#if defined(__linux__)
    if (pipe2(fds, O_CLOEXEC) != 0) {
        LOG_ERROR("ProcessManager", "pipe2(O_CLOEXEC) failed (errno=" + std::to_string(errno) + ")");
        return false;
    }
#else
    if (pipe(fds) != 0) {
        LOG_ERROR("ProcessManager", "pipe() failed (errno=" + std::to_string(errno) + ")");
        return false;
    }
    // Set CLOEXEC manually (best-effort)
    fcntl(fds[0], F_SETFD, fcntl(fds[0], F_GETFD) | FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, fcntl(fds[1], F_GETFD) | FD_CLOEXEC);
#endif

    pid_ = fork();

    if (pid_ == 0) {
        // ---------------- CHILD ----------------
        // Child: we will write to fds[1] if anything fails before exec.
        // Close the read end in child.
        close(fds[0]);

        if (mameExitSession_) {
            setenv("RETROFE_MAME_EXIT_DIR", mameExitSession_->directory.c_str(), 1);
            setenv("RETROFE_MAME_EXIT_TOKEN", mameExitSession_->token.c_str(), 1);
        }
        else {
            unsetenv("RETROFE_MAME_EXIT_DIR");
            unsetenv("RETROFE_MAME_EXIT_TOKEN");
        }

        // Start a new session/process group so parent can signal -pgid_ safely.
        if (setsid() == -1) {
            int e = errno; (void)!write(fds[1], &e, sizeof(e)); _exit(127);
        }

        // Host launches use flatpak-spawn --directory, so the working
        // directory does not also need to exist inside the sandbox.
        if (!usingFlatpakHostSpawn_ &&
            !currentDirectory.empty() &&
            chdir(currentDirectory.c_str()) != 0) {
            int e = errno; (void)!write(fds[1], &e, sizeof(e)); _exit(127);
        }

        // Capture host AppImage diagnostics while preserving the existing
        // silent behavior for every other kind of launch.
        const std::string childOutputPath = usingFlatpakHostSpawn_
            ? appImageDiagnosticLogPath()
            : "/dev/null";
        const int childOutputFlags = usingFlatpakHostSpawn_
            ? O_WRONLY | O_CREAT | O_TRUNC
            : O_WRONLY;
        if (int childOutput = open(childOutputPath.c_str(), childOutputFlags, 0644);
            childOutput != -1) {
            dup2(childOutput, STDOUT_FILENO);
            dup2(childOutput, STDERR_FILENO);
            close(childOutput);
        }

        // Exec. On success, CLOEXEC will close fds[1] so parent sees EOF.
        execvp(commandArgv[0], commandArgv.data());

        // If we got here, exec failed. Send errno to parent, then exit.
        {
            int e = errno;
            (void)!write(fds[1], &e, sizeof(e));
        }
        _exit(127);
    }

    // ---------------- PARENT ----------------
    if (pid_ < 0) {
        // fork failed
        close(fds[0]); close(fds[1]);
        LOG_ERROR("ProcessManager", "Failed to fork a new process (errno=" + std::to_string(errno) + ")");
        pid_ = -1;
        pgid_ = -1;
        return false;
    }

    // Provisional pgid (valid if child succeeds)
    pgid_ = pid_;

    // Parent: close write end, read errno (if any)
    close(fds[1]);

    // Blocking read of exactly sizeof(int). EOF => success.
    int child_errno = 0;
    ssize_t nread = 0;
    while (true) {
        nread = read(fds[0], &child_errno, sizeof(child_errno));
        if (nread >= 0) break;
        if (errno == EINTR) continue;
        // Read error: treat as failure conservatively
        LOG_ERROR("ProcessManager", "Launch status read failed (errno=" + std::to_string(errno) + ")");
        (void)waitpid(pid_, nullptr, 0);
        close(fds[0]);
        pid_ = -1; pgid_ = -1;
        return false;
    }
    close(fds[0]);

    if (nread == 0) {
        // EOF: exec succeeded (CLOEXEC closed the fd in the child).
        if (usingFlatpakHostSpawn_) {
            LOG_INFO("ProcessManager", "Successfully started flatpak-spawn host proxy; group PID: " + std::to_string(pid_));
        }
        else {
            LOG_INFO("ProcessManager", "Successfully forked & exec'd; group PID: " + std::to_string(pid_));
        }
        return true;
    }

    if (nread == sizeof(child_errno)) {
        // Child reported exec failure. Reap and report.
        int status = 0; (void)waitpid(pid_, &status, 0);
        LOG_ERROR("ProcessManager",
            "execvp failed (" + std::to_string(child_errno) + "): " + std::string(strerror(child_errno)));
        pid_ = -1; pgid_ = -1;
        return false;
    }

    // Short/partial read: unexpected�treat as failure.
    {
        int status = 0; (void)waitpid(pid_, &status, 0);
        LOG_ERROR("ProcessManager", "Launch status unknown (short read). Treating as failure.");
        pid_ = -1; pgid_ = -1;
        return false;
    }
}

bool UnixProcessManager::tryGetExitCode(int& outExitCode) const {
    if (pid_ > 0) return false; // still running or not yet reaped
    if (lastExitCode_ < 0) return false; // unknown
    outExitCode = lastExitCode_;
    return true;
}

WaitResult UnixProcessManager::wait(double timeoutSeconds, const std::function<bool()>& userInputCheck, const FrameTickCallback& onFrameTick) {
    if (!isRunning()) {
        LOG_ERROR("ProcessManager", "Wait called but no process is running.");
        return WaitResult::Error;
    }

    auto startTime = std::chrono::steady_clock::now();
    auto lastFrameTime = startTime;

    while (true) {
        if (userInputCheck && userInputCheck()) {
            return WaitResult::UserInput;
        }

        auto now = std::chrono::steady_clock::now();
        auto elapsedFrameMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFrameTime).count();

        if (elapsedFrameMs >= 33) {
            if (onFrameTick) onFrameTick();

            if (releaseMameForeground()) return WaitResult::ForegroundReleased;

            int status = 0;
            pid_t result = waitpid(pid_, &status, WNOHANG);
            if (result == pid_) {
                // NEW: capture a meaningful exit code
                if (WIFEXITED(status))      lastExitCode_ = WEXITSTATUS(status);
                else if (WIFSIGNALED(status)) lastExitCode_ = 128 + WTERMSIG(status);
                else                          lastExitCode_ = 0; // generic �ended� code

                LOG_INFO("ProcessManager", "Process " + std::to_string(pid_) + " has exited with code " + std::to_string(lastExitCode_) + ".");
                pid_ = -1;
                return WaitResult::ProcessExit;
            }

            if (timeoutSeconds > 0) {
                auto elapsedTotalSec = std::chrono::duration_cast<std::chrono::seconds>(now - startTime).count();
                if (elapsedTotalSec >= timeoutSeconds) {
                    return WaitResult::Timeout;
                }
            }
            lastFrameTime = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void UnixProcessManager::terminate() {
    if (!isRunning()) {
        LOG_WARNING("ProcessManager", "Terminate called but no process was running.");
        return;
    }

    const pid_t target_pgid = (pgid_ > 0 ? pgid_ : pid_);
    const pid_t target_pid = pid_;

    LOG_INFO("ProcessManager", "Attempting graceful termination of process group " + std::to_string(target_pgid) + " (child pid " + std::to_string(target_pid) + ") with SIGTERM.");
    if (usingFlatpakHostSpawn_) {
        LOG_INFO("ProcessManager", "Terminating flatpak-spawn; --watch-bus will terminate the host AppImage.");
    }

    auto waitChildExitTimed = [&](int ms_timeout) -> bool {
        int status = 0;
        const int step_ms = 50;
        for (int waited = 0; waited <= ms_timeout; waited += step_ms) {
            if (releaseMameForeground()) return true;
            pid_t r = waitpid(target_pid, &status, WNOHANG);
            if (r == target_pid) {
                if (WIFEXITED(status))      lastExitCode_ = WEXITSTATUS(status);
                else if (WIFSIGNALED(status)) lastExitCode_ = 128 + WTERMSIG(status);
                else                          lastExitCode_ = 0;

                if (WIFEXITED(status)) {
                    LOG_INFO("ProcessManager", "Child " + std::to_string(target_pid) + " exited with code " + std::to_string(lastExitCode_) + ".");
                }
                else if (WIFSIGNALED(status)) {
                    LOG_INFO("ProcessManager", "Child " + std::to_string(target_pid) + " killed by signal " + std::to_string(WTERMSIG(status)) + " (exit=" + std::to_string(lastExitCode_) + ").");
                }
                else {
                    LOG_INFO("ProcessManager", "Child " + std::to_string(target_pid) + " reaped (exit=" + std::to_string(lastExitCode_) + ").");
                }
                if (kill(-target_pgid, 0) != 0 && errno == ESRCH) return true;
            }
            if (r < 0 && errno != ECHILD) {
                LOG_WARNING("ProcessManager", "waitpid transient error (errno=" + std::to_string(errno) + ").");
            }
            else if (r < 0 && errno == ECHILD) {
                lastExitCode_ = 0;
                LOG_INFO("ProcessManager", "No child to reap (ECHILD). Treating as already exited.");
                if (kill(-target_pgid, 0) != 0 && errno == ESRCH) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(step_ms));
        }
        return false;
        };

    auto reapAllChildrenNonBlocking = [&]() {    
        int total = 0;
        for (;;) {
            int status = 0;
            pid_t r = waitpid(-target_pgid, &status, WNOHANG);
            if (r > 0) { ++total; continue; }
            if (r == 0 || (r < 0 && errno == ECHILD)) break;
            break;
        }
        if (total > 0) {
            LOG_INFO("ProcessManager", "Reaped " + std::to_string(total) + " additional child(ren).");
        }
        };

    // polite then sledgehammer (existing behavior)
    auto send_group = [&](int sig, const char* name) {
        int rc = kill(-target_pgid, sig);
        if (rc == -1) {
            LOG_ERROR("ProcessManager", std::string("Failed to send ") + name + " to PGID " + std::to_string(target_pgid) + " (errno=" + std::to_string(errno) + "). Falling back to PID " + std::to_string(target_pid) + ".");
            (void)kill(target_pid, sig);
        }
        else {
            LOG_INFO("ProcessManager", std::string("Sent ") + name + " to PGID " + std::to_string(target_pgid) + ".");
        }
        };

    // Our native MAME responds to SIGTERM by scheduling normal main-thread exit.
    // Retain the trigger fallback only for older binaries without the handoff protocol.
    const bool isMame = isMameExeName(executableName_);
    const pid_t nativeMamePid = mameExitSession_ ? mameExitSession_->nativePid(target_pgid) : -1;
    if (isMame && nativeMamePid > 1) {
        LOG_INFO("ProcessManager", "Requesting native MAME shutdown with SIGTERM, pid=" +
            std::to_string(nativeMamePid));
        // Signal only MAME so the wrapper can observe ready, switch workspace,
        // and publish foreground while MAME is writing its save files.
        kill(nativeMamePid, SIGTERM);
        if (waitChildExitTimed(120000)) {
            if (pid_ < 0) return;
            reapAllChildrenNonBlocking();
            pid_ = -1; pgid_ = -1;
            return;
        }
        LOG_ERROR("ProcessManager", "Native MAME did not release foreground or exit in 120 seconds; forcing shutdown.");
        send_group(SIGKILL, "SIGKILL");
        (void)waitChildExitTimed(2000);
        reapAllChildrenNonBlocking();
        pid_ = -1; pgid_ = -1;
        return;
    }
    if (isMame && !workingDirectory_.empty()) {
        fs::path mameTriggerPath = fs::path(workingDirectory_) / "mame_exit.trigger";
        std::ofstream triggerFile(mameTriggerPath.string(), std::ios::out | std::ios::trunc);
        if (triggerFile.good()) {
            triggerFile.close();
            LOG_INFO("ProcessManager", "MAME detected - wrote exit trigger: " + mameTriggerPath.string());

            if (waitChildExitTimed(8000)) {
                if (pid_ < 0) return; // Foreground released; background supervisor owns the group.
                LOG_INFO("ProcessManager", "MAME exited cleanly after trigger.");
                std::error_code ec;
                fs::remove(mameTriggerPath, ec);
                reapAllChildrenNonBlocking();
                pid_ = -1; pgid_ = -1;
                return;
            }

            // MAME did not exit in time; remove trigger and escalate
            std::error_code ec;
            fs::remove(mameTriggerPath, ec);
            if (ec) {
                LOG_WARNING("ProcessManager", "Failed to remove MAME exit trigger (" + mameTriggerPath.string() + "): " + ec.message());
            }
            else {
                LOG_INFO("ProcessManager", "MAME did not exit in time; removed exit trigger and escalating.");
            }
        }
        else {
            LOG_WARNING("ProcessManager", "MAME detected but could not write exit trigger: " + mameTriggerPath.string());
        }
    }

    send_group(SIGTERM, "SIGTERM");
    if (waitChildExitTimed(isMame ? 10000 : 500)) {
        if (pid_ < 0) return;
        reapAllChildrenNonBlocking();
        pid_ = -1; pgid_ = -1;
        LOG_INFO("ProcessManager", "Process group terminated gracefully after SIGTERM.");
        return;
    }

    LOG_WARNING("ProcessManager", "Process group did not respond to SIGTERM. Escalating to SIGKILL.");
    send_group(SIGKILL, "SIGKILL");
    (void)waitChildExitTimed(2000);
    reapAllChildrenNonBlocking();

    pid_ = -1; pgid_ = -1;
    LOG_INFO("ProcessManager", "Terminate() complete.");
}


bool UnixProcessManager::isRunning() const {
    if (pid_ <= 0) {
        return false;
    }
    // Use kill with signal 0 to check for process existence without sending a signal.
    return (kill(pid_, 0) == 0);
}
#endif
