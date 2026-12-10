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

 // --- Core Required Headers ---
#include "Launcher.h"
#ifdef RETROFE_HAVE_FFMPEG
#include "../Video/FFmpegVideo.h"
#endif
#include "MameSoftwareResolver.h"
#include "../Collection/CollectionInfoBuilder.h"
#include "../Collection/Item.h"
#include "../Database/Configuration.h"
#include "../Database/GlobalOpts.h"
#include "../Database/LocalHiScores.h"
#include "../Graphics/Component/Component.h"
#include "../Graphics/Page.h"
#include "../RetroFE.h"
#include "../SDL.h"
#include "../Utility/Log.h"
#include "../Utility/Utils.h"

// --- C++ Standard Library ---
#include <chrono>
#include <cstdint>
#include <cstdlib> // For getenv
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>  // For std::unique_ptr
#include <optional>
#include <sstream>
#include <thread>
#include <algorithm>
#include <vector>

// --- New Refactored Components ---
#include "Input/InputMonitor.h"
#include "Platform/IProcessManager.h"
#include "Util/RestrictorGuard.h"

// --- Concrete Implementations (Platform-Specific) ---
#ifdef WIN32
#include "Platform/Windows/WindowsProcessManager.h"
#else
#include "Platform/Unix/UnixProcessManager.h"
#endif


namespace fs = std::filesystem;

namespace {
constexpr const char* kMameMachineVariable = "%MAME_MACHINE%";
constexpr const char* kMameSoftwareListVariable = "%MAME_SOFTWARELIST%";
constexpr const char* kMameSoftwareVariable = "%MAME_SOFTWARE%";

bool usesMameSoftwareVariables(const std::string& value) {
    return value.find(kMameMachineVariable) != std::string::npos ||
        value.find(kMameSoftwareListVariable) != std::string::npos ||
        value.find(kMameSoftwareVariable) != std::string::npos;
}

std::optional<fs::path> findMameHashDirectory(
    const std::string& executablePath,
    const std::string& currentDirectory) {
    std::vector<fs::path> candidates;
    if (!currentDirectory.empty()) candidates.emplace_back(fs::path(currentDirectory) / "hash");

    const fs::path executable(executablePath);
    if (executable.has_parent_path()) candidates.emplace_back(executable.parent_path() / "hash");
    candidates.emplace_back(fs::path(Configuration::absolutePath) / "emulators" / "mame" / "hash");

    for (const auto& candidate : candidates) {
        std::error_code error;
        if (fs::is_directory(candidate, error) && !error) return candidate;
    }
    return std::nullopt;
}

std::optional<fs::path> findMameHiscoreDat(
    const std::string& executablePath,
    const std::string& currentDirectory) {
    std::vector<fs::path> candidates;
    if (!currentDirectory.empty())
        candidates.emplace_back(fs::path(currentDirectory) / "plugins" / "hiscore" / "hiscore.dat");

    const fs::path executable(executablePath);
    if (executable.has_parent_path())
        candidates.emplace_back(executable.parent_path() / "plugins" / "hiscore" / "hiscore.dat");
    candidates.emplace_back(fs::path(Configuration::absolutePath) / "emulators" / "mame" /
        "plugins" / "hiscore" / "hiscore.dat");

    for (const auto& candidate : candidates) {
        std::error_code error;
        if (fs::is_regular_file(candidate, error) && !error) return candidate;
    }
    return std::nullopt;
}

class LiveHiScoreSessionGuard {
public:
    ~LiveHiScoreSessionGuard() {
        stop();
    }

    void start(
        const LocalScoreQuery& query,
        const std::vector<LocalHiScoreStorageHint>& storageHints,
        std::uint16_t port) {
        active_ = LocalHiScores::getInstance().beginLiveSession(query, storageHints, port);
    }

    void stop() {
        if (!active_) return;
        LocalHiScores::getInstance().endLiveSession();
        active_ = false;
    }

private:
    bool active_ = false;
};
}

Launcher::Launcher(Configuration& c, RetroFE& retroFe)
	: config_(c),
	retroFeInstance_(retroFe) {
}

static std::string replaceVariables(std::string str,
	const std::string& itemFilePath,
	const std::string& itemName,
	const std::string& itemFilename,
	const std::string& itemDirectory,
	const std::string& itemCollectionName) {
	str = Utils::replace(str, "%ITEM_FILEPATH%", itemFilePath);
	str = Utils::replace(str, "%ITEM_NAME%", itemName);
	str = Utils::replace(str, "%ITEM_FILENAME%", itemFilename);
	str = Utils::replace(str, "%ITEM_DIRECTORY%", itemDirectory);
	str = Utils::replace(str, "%ITEM_COLLECTION_NAME%", itemCollectionName);
	str = Utils::replace(str, "%RETROFE_PATH%", Configuration::absolutePath);
	str = Utils::replace(str, "%COLLECTION_PATH%", Utils::combinePath(Configuration::absolutePath, "collections", itemCollectionName));
#ifdef WIN32
	str = Utils::replace(str, "%RETROFE_EXEC_PATH%", Utils::combinePath(Configuration::absolutePath, "retrofe", "RetroFE.exe"));
	const char* comspec = std::getenv("COMSPEC");
	if (comspec) {
		str = Utils::replace(str, "%CMD%", std::string(comspec));
	}
#else
	str = Utils::replace(str, "%RETROFE_EXEC_PATH%", Utils::combinePath(Configuration::absolutePath, "RetroFE"));
#endif

	return str;
}

// Utility: uniform outcome logging
static void logHookOutcome(const char* phase, int waitedMs, IProcessManager& mgr) {
    int code = -1;
    if (mgr.tryGetExitCode(code)) {
        LOG_INFO("Launcher",
            std::string(phase) + " complete (exit=" + std::to_string(code) +
            ", waited=" + std::to_string(waitedMs) + " ms).");
        return;
    }

    if (waitedMs > 0) {
        LOG_INFO("Launcher",
            std::string(phase) + " still running after " + std::to_string(waitedMs) +
            " ms; continuing.");
    }
    else {
        LOG_INFO("Launcher", std::string(phase) + " started (fire-and-forget).");
    }
}

bool Launcher::run(std::string collection, Item* collectionItem, Page* currentPage, bool isAttractMode) {
    //
    // --- STEP 1-5: GATHER AND PREPARE ALL LAUNCH PARAMETERS ---
    //
    std::string launcherName = collectionItem->collectionInfo->launcher;
    std::string launcherFile = Utils::combinePath(Configuration::absolutePath, "collections", collection, "launchers", collectionItem->name + ".conf");

    // Priority:
    //  1) /collections/<collection>/launchers/<item>.conf  (single-line launcher id)
    //  2) local launcher named the same as the item        (launchers.local/<item>.conf -> localLaunchers.<collection>.<item>.*)
    //  3) collection-specific launcher                     (launcher(.<os>).conf import)

    // 1) Per-item launcher override file
    if (std::ifstream launcherStream(launcherFile); launcherStream.good()) {
        std::string line;
        if (std::getline(launcherStream, line)) {
            // Trim whitespace (helps avoid "retroarch\r" etc)
            line.erase(line.find_last_not_of(" \t\r\n") + 1);
            line.erase(0, line.find_first_not_of(" \t\r\n"));

            if (!line.empty()) {
                std::string localLauncherKey = "localLaunchers." + collection + "." + line;
                launcherName = config_.propertyPrefixExists(localLauncherKey) ? (collection + "." + line) : line;
                LOG_INFO("Launcher", "Using per-item launcher override: " + launcherName);
            }
        }
    }
    // 2) Auto-match item-named local launcher (skip /launchers/ folder entirely)
    else if (config_.propertyExists("localLaunchers." + collection + "." + collectionItem->name + ".executable")) {
        launcherName = collection + "." + collectionItem->name;
        LOG_INFO("Launcher", "Using item-named local launcher: " + launcherName);
    }
    // 3) Collection-specific launcher fallback
    else if (launcherName == collectionItem->collectionInfo->launcher) {
        std::string collectionLauncherKey = "collectionLaunchers." + collection;
        if (config_.propertyPrefixExists(collectionLauncherKey)) {
            launcherName = collectionItem->collectionInfo->name;
            LOG_INFO("Launcher", "Using collection-specific launcher: " + launcherName);
        }
    }

    // Lambda helpers: property fallback chain (local -> collection -> global)
    auto getPropChainStr = [&](const std::string& leaf, std::string& out) -> bool {
        if (config_.getProperty("localLaunchers." + launcherName + "." + leaf, out)) return true;
        if (config_.getProperty("collectionLaunchers." + launcherName + "." + leaf, out)) return true;
        if (config_.getProperty("launchers." + launcherName + "." + leaf, out)) return true;
        return false;
        };
    auto getPropChainBool = [&](const std::string& leaf, bool& out) -> bool {
        if (config_.getProperty("localLaunchers." + launcherName + "." + leaf, out)) return true;
        if (config_.getProperty("collectionLaunchers." + launcherName + "." + leaf, out)) return true;
        if (config_.getProperty("launchers." + launcherName + "." + leaf, out)) return true;
        return false;
        };

    std::string executablePath, selectedItemsDirectory, selectedItemsPath, extensionstr, matchedExtension, args;
    std::optional<MameSoftwareIdentity> mameSoftwareIdentity;
    std::vector<LocalHiScoreStorageHint> mameStorageHints;

    bool liveHiscores = false;
    getPropChainBool("liveHiscores", liveHiscores);

    const bool hasAnyMameMetadata = !collectionItem->mameMachine.empty() ||
        !collectionItem->mameSoftwareList.empty() || !collectionItem->mameSoftware.empty();
    const bool hasCompleteMameMetadata = !collectionItem->mameMachine.empty() &&
        !collectionItem->mameSoftwareList.empty() && !collectionItem->mameSoftware.empty();
    if (hasAnyMameMetadata && !hasCompleteMameMetadata) {
        LOG_ERROR("Launcher", "Incomplete MAME identity metadata for " + collectionItem->name +
            "; mamemachine, mamesoftwarelist, and mamesoftware must be supplied together.");
        return false;
    }
    if (hasCompleteMameMetadata) {
        mameSoftwareIdentity = MameSoftwareIdentity{
            collectionItem->mameMachine,
            collectionItem->mameSoftwareList,
            collectionItem->mameSoftware
        };
    }

    if (!getPropChainStr("executable", executablePath)) {
        LOG_ERROR("Launcher", "Launcher executable not found for: " + launcherName);
        return false;
    }
    if (!extensions(extensionstr, collection)) {
        LOG_ERROR("Launcher", "No file extensions configured for collection: " + collection);
        return false;
    }
    if (!collectionDirectory(selectedItemsDirectory, collection)) {
        LOG_ERROR("Launcher", "No valid directory found for collection: " + collection);
        return false;
    }

    getPropChainStr("arguments", args);

    if (!collectionItem->filepath.empty()) {
        selectedItemsDirectory = collectionItem->filepath;
        LOG_DEBUG("Launcher", "Using filepath from item: " + selectedItemsDirectory);
    }

    if (collectionItem->file.empty()) {
        findFile(selectedItemsPath, matchedExtension, selectedItemsDirectory, collectionItem->name, extensionstr);
    }
    else {
        findFile(selectedItemsPath, matchedExtension, selectedItemsDirectory, collectionItem->file, extensionstr);
    }

    // 1) Variable replacement (exe + args)
    LOG_DEBUG("Launcher", "Path before variable replacement: " + executablePath);
    args = replaceVariables(args, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);
    executablePath = replaceVariables(executablePath, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);
    LOG_INFO("Launcher", "Path after variable replacement: " + executablePath);

    // 2) Absolutize executable path only when it is an actual relative path.
    // Bare executable names such as "mame" are left unchanged so execvp()
    // can resolve them through PATH.
    std::filesystem::path finalExePath(executablePath);

    if (!finalExePath.is_absolute() && finalExePath.has_parent_path()) {
        finalExePath = std::filesystem::path(Configuration::absolutePath) / finalExePath;
        executablePath = finalExePath.string();
        LOG_INFO("Launcher", "Resolved relative executable path to: " + executablePath);
    }

    // 3) Determine working directory (default = dir of exe), then fallback chain, then variable replacement
    std::string currentDirectory = Utils::getDirectory(executablePath); // Start with a sensible default
    getPropChainStr("currentDirectory", currentDirectory); // The helper will overwrite 'currentDirectory' if the property is found
    currentDirectory = replaceVariables(currentDirectory, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);

    if (usesMameSoftwareVariables(args)) {
        MameSoftwareResolution resolution;
        if (mameSoftwareIdentity) {
            resolution.identity = *mameSoftwareIdentity;
        }
        else {
            const auto hashDirectory = findMameHashDirectory(executablePath, currentDirectory);
            if (!hashDirectory) {
                LOG_ERROR("Launcher", "Unable to locate MAME's hash directory while resolving " + collectionItem->name + ".");
                return false;
            }
            const auto hiscoreDat = findMameHiscoreDat(executablePath, currentDirectory);
            resolution = MameSoftwareResolver::resolve(
                *hashDirectory,
                selectedItemsPath,
                collectionItem->name,
                hiscoreDat.value_or(fs::path()),
                false);
        }
        if (!resolution) {
            LOG_ERROR("Launcher", "Unable to resolve MAME software for " + collectionItem->name + ": " + resolution.error + ".");
            return false;
        }
        if (args.find(kMameSoftwareListVariable) != std::string::npos &&
            resolution.identity.softwareList.empty()) {
            LOG_ERROR("Launcher", "MAME's software-list name is unknown for " + collectionItem->name +
                "; use a literal machine argument with %MAME_SOFTWARE% for this launcher.");
            return false;
        }
        if (args.find(kMameMachineVariable) != std::string::npos &&
            resolution.identity.machine.empty()) {
            LOG_ERROR("Launcher", "MAME's machine name is unknown for " + collectionItem->name +
                "; add mamemachine metadata or use a literal machine argument.");
            return false;
        }

        args = Utils::replace(args, kMameMachineVariable, resolution.identity.machine);
        args = Utils::replace(args, kMameSoftwareListVariable, resolution.identity.softwareList);
        args = Utils::replace(args, kMameSoftwareVariable, resolution.identity.software);
        mameSoftwareIdentity = resolution.identity;
        const std::string owner = !resolution.identity.softwareList.empty()
            ? resolution.identity.softwareList
            : resolution.identity.machine;
        LOG_INFO("Launcher", "Resolved " + collectionItem->name + " to MAME software " +
            owner + ":" + resolution.identity.software + ".");
    }

    if (liveHiscores && mameSoftwareIdentity &&
        LocalHiScores::getInstance().needsMameStorageHints({
            collectionItem->name,
            mameSoftwareIdentity->machine,
            mameSoftwareIdentity->softwareList,
            mameSoftwareIdentity->software
        })) {
        const auto hashDirectory = findMameHashDirectory(executablePath, currentDirectory);
        if (hashDirectory) {
            const MameSoftwareResolution description = MameSoftwareResolver::describe(
                *hashDirectory, *mameSoftwareIdentity);
            if (description) {
                mameStorageHints.reserve(description.storageAreas.size());
                for (const auto& area : description.storageAreas) {
                    mameStorageHints.push_back({area.name, area.size});
                    LOG_INFO("Launcher", "MAME software storage area " + area.name + " has " +
                        std::to_string(area.size) + " bytes (part " + area.part +
                        ", interface " + area.interfaceName +
                        (area.slot.empty() ? std::string() : ", slot " + area.slot) + ").");
                }
            }
            else {
                LOG_WARNING("Launcher", "Unable to read MAME storage metadata for " +
                    collectionItem->name + ": " + description.error + ".");
            }
        }
        else {
            LOG_WARNING("Launcher", "Unable to locate MAME's hash directory for live storage metadata.");
        }
    }

    // Flags
    bool reboot = false;
    getPropChainBool("reboot", reboot);
    bool quitComboEnabled = true;
    getPropChainBool("quitCombo", quitComboEnabled);

    std::uint16_t liveHiscoresPort = 32123;
    std::string liveHiscoresPortText;
    if (getPropChainStr("liveHiscoresPort", liveHiscoresPortText)) {
        try {
            const int configuredPort = std::stoi(liveHiscoresPortText);
            if (configuredPort >= 1 && configuredPort <= 65535) {
                liveHiscoresPort = static_cast<std::uint16_t>(configuredPort);
            }
            else {
                LOG_WARNING("Launcher", "liveHiscoresPort is outside the valid range; using 32123.");
            }
        }
        catch (const std::exception&) {
            LOG_WARNING("Launcher", "Invalid liveHiscoresPort value; using 32123.");
        }
    }

    LOG_INFO("Launcher",
        std::string("quitCombo for launcher \"") + launcherName +
        "\": " + (quitComboEnabled ? "enabled" : "disabled"));

    bool unloadSDL = config_.getBool(OPTION_UNLOADSDL, false);

    // ---- Nested RetroFE detection (parent should NOT own quit) ----
    auto toLower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
            [](unsigned char c) { return (unsigned char)std::tolower(c); });
        return s;
        };

    const std::string launchedExeName = toLower(Utils::getFileName(executablePath));
    const bool launchingNestedRetroFE =
        (launchedExeName == "retrofe.exe" || launchedExeName == "retrofe");

    // Build onFrameTick once (reused for pre wait, main wait, and optionally post wait)
    FrameTickCallback onFrameTick;
    if (unloadSDL) {
        auto start = std::chrono::steady_clock::now();
        onFrameTick = [this, currentPage, t = start]() mutable {
            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - t).count();
            t = now;
            if (dt > 0.1f) dt = 0.0167f;
            if (currentPage) currentPage->update(dt);
            };
    }
    else {
        Uint64 start = SDL_GetPerformanceCounter();
        const char* disableSkipEnv = std::getenv("RETROFE_DISABLE_SECONDARY_SKIP");
        const bool disableSecondarySkip = (disableSkipEnv && std::strcmp(disableSkipEnv, "1") == 0);
        onFrameTick = [this, currentPage, last = start, disableSecondarySkip,
                       lastHash = std::vector<uint64_t>{},
                       hashValid = std::vector<bool>{},
                       forceFrames = std::vector<int>{}]() mutable {
            Uint64 now = SDL_GetPerformanceCounter();
            double f = static_cast<double>(SDL_GetPerformanceFrequency());
            float  dt = static_cast<float>((now - last) / f);
            last = now;
            if (dt > 0.1f) dt = 0.0167f;
            auto* mp = MusicPlayer::getInstance();
            if (mp) mp->pump();

            if (!currentPage) return;
            currentPage->update(dt);
#ifdef RETROFE_HAVE_FFMPEG
            FFmpegVideo::collectRetired();
#endif

            const int screenCount = SDL::getScreenCount();
            bool multiple_display = screenCount > 1;
            if (config_.getBool(OPTION_ANIMATEDURINGGAME, true) && multiple_display) {
                if (static_cast<int>(lastHash.size()) != screenCount) {
                    lastHash.assign(screenCount, 0);
                    hashValid.assign(screenCount, false);
                    forceFrames.assign(screenCount, 2);
                }
                for (int i = 0; i < screenCount; ++i) {
                    if (currentPage->isGraphicsSuspended(i)) continue;
                    SDL_Renderer* r = SDL::getRenderer(i);
                    if (!r) continue;
                    if (i >= 1 && !disableSecondarySkip) {
                        uint64_t h = 0;
                        const bool ok = currentPage->computeMonitorRenderHash(i, h);
                        if (ok) {
                            Component::hashMixU64(h, static_cast<uint64_t>(SDL::getWindowWidth(i)));
                            Component::hashMixU64(h, static_cast<uint64_t>(SDL::getWindowHeight(i)));
                            Component::hashMixU64(h, static_cast<uint64_t>(SDL::getDisplayWidth(i)));
                            Component::hashMixU64(h, static_cast<uint64_t>(SDL::getDisplayHeight(i)));
                            Component::hashMixU64(h, static_cast<uint64_t>(SDL::getRotation(i)));
                            Component::hashMixU64(h, SDL::isMirrorEnabled(i) ? 1ULL : 0ULL);
                        }
                        if (forceFrames[i] == 0 && ok && hashValid[i] && lastHash[i] == h) {
                            continue;
                        }
                        lastHash[i] = h;
                        hashValid[i] = ok;
                        if (forceFrames[i] > 0) --forceFrames[i];
                    }
                    SDL::startVideoFrame(r);
                    currentPage->prepareVideoFrames(i);
                    SDL_SetRenderTarget(r, nullptr);
                    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
                    SDL_RenderClear(r);
                    currentPage->draw(i);
                    SDL_RenderPresent(r);
                }
            }
            };
    }

    // --- PRE HOOK (supports prewait in ms or bool) ---
    {
        std::string preExe;
        if (getPropChainStr("preexecutable", preExe)) {
            std::string preArgs, preCwd;

            enum class PreWaitMode { NoWait, Indefinite, UpToMs };
            PreWaitMode preWaitMode = PreWaitMode::NoWait;
            int preWaitMs = 0;

            std::string preWaitRaw;
            if (getPropChainStr("prewait", preWaitRaw)) {
                std::string s = preWaitRaw;
                s.erase(std::remove_if(s.begin(), s.end(), ::isspace), s.end());
                std::transform(s.begin(), s.end(), s.begin(), ::tolower);

                bool isNumeric = !s.empty() && std::all_of(s.begin(), s.end(), ::isdigit);
                if (s == "true") {
                    preWaitMode = PreWaitMode::Indefinite;
                }
                else if (s == "false") {
                    preWaitMode = PreWaitMode::NoWait;
                }
                else if (isNumeric) {
                    preWaitMs = std::stoi(s);
                    preWaitMode = (preWaitMs > 0) ? PreWaitMode::UpToMs : PreWaitMode::NoWait;
                }
                else {
                    LOG_WARNING("Launcher", "Invalid prewait value: " + preWaitRaw + " (expected true/false/integer milliseconds). Treating as NoWait.");
                }
            }
            else {
                bool preWaitBool = true;
                if (getPropChainBool("prewait", preWaitBool) && preWaitBool)
                    preWaitMode = PreWaitMode::Indefinite;
            }

            getPropChainStr("prearguments", preArgs);
            getPropChainStr("precurrentDirectory", preCwd);

            preExe = replaceVariables(preExe, selectedItemsPath, collectionItem->name,
                Utils::getFileName(selectedItemsPath),
                selectedItemsDirectory, collection);
            preArgs = replaceVariables(preArgs, selectedItemsPath, collectionItem->name,
                Utils::getFileName(selectedItemsPath),
                selectedItemsDirectory, collection);
            if (preCwd.empty()) preCwd = Utils::getDirectory(preExe);
            preCwd = replaceVariables(preCwd, selectedItemsPath, collectionItem->name,
                Utils::getFileName(selectedItemsPath),
                selectedItemsDirectory, collection);

            std::filesystem::path pExe(preExe), pCwd(preCwd);
            if (!pExe.is_absolute()) pExe = std::filesystem::path(Configuration::absolutePath) / pExe;
            if (!pCwd.is_absolute()) pCwd = std::filesystem::path(Configuration::absolutePath) / pCwd;

            if (!std::filesystem::exists(pExe)) {
                LOG_WARNING("Launcher", "Pre-hook executable not found, skipping: " + pExe.string());
            }
            else {
                std::unique_ptr<IProcessManager> preMgr;
#ifdef WIN32
                preMgr = std::make_unique<WindowsProcessManager>();
#else
                preMgr = std::make_unique<UnixProcessManager>();
#endif
                LOG_INFO("Launcher",
                    std::string("Pre-hook launching: ") + pExe.string() +
                    (preArgs.empty() ? "" : (" " + preArgs)));

                if (!preMgr->launch(pExe.string(), preArgs, pCwd.string())) {
                    LOG_ERROR("Launcher", "Pre-hook failed to start: " + pExe.string());
                    return false;
                }

                switch (preWaitMode) {
                    case PreWaitMode::Indefinite: {
                        LOG_INFO("Launcher", "Waiting indefinitely for pre-hook.");
                        auto t0 = std::chrono::steady_clock::now();

                        if (!preMgr->launch(pExe.string(), preArgs, pCwd.string())) {
                            LOG_ERROR("Launcher", "Pre-hook failed to start: " + pExe.string());
                            return false;
                        }

                        preMgr->wait(0, nullptr, onFrameTick);

                        int waitedMs = static_cast<int>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0
                            ).count()
                            );

                        logHookOutcome("Pre-hook", waitedMs, *preMgr);
                        break;
                    }

                    case PreWaitMode::UpToMs: {
                        LOG_INFO("Launcher", std::string("Waiting up to ") + std::to_string(preWaitMs) + " ms for pre-hook (non-blocking).");

                        if (!preMgr->simpleLaunch(pExe.string(), preArgs, pCwd.string())) {
                            LOG_ERROR("Launcher", "Pre-hook failed to start: " + pExe.string());
                            return false;
                        }

                        auto t0 = std::chrono::steady_clock::now();

                        while (std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count() < preWaitMs) {
                            if (onFrameTick)
                                onFrameTick();

                            std::this_thread::sleep_for(std::chrono::milliseconds(33));
                        }

                        LOG_INFO("Launcher", std::string("Pre-hook still running after ")
                            + std::to_string(preWaitMs) + " ms; continuing.");
                        break;
                    }

                    case PreWaitMode::NoWait:
                    default: {
                        if (!preMgr->simpleLaunch(pExe.string(), preArgs, pCwd.string())) {
                            LOG_ERROR("Launcher", "Pre-hook failed to start: " + pExe.string());
                            return false;
                        }

                        LOG_INFO("Launcher", "Pre-hook started (fire-and-forget).");
                        break;
                    }
                }
            }
        }
        else {
            LOG_DEBUG("Launcher", "No preexecutable configured; skipping pre hook.");
        }
    }

    //
    // --- STEP 6: EXECUTION ---
    //

    // 6a) Create the platform-specific process manager
    std::unique_ptr<IProcessManager> processManager;
#ifdef WIN32
    processManager = std::make_unique<WindowsProcessManager>();
#else
    processManager = std::make_unique<UnixProcessManager>();
#endif

    // 6c) Launch the main process
#ifndef WIN32
    if (launchedExeName.rfind("mame", 0) == 0) {
        std::error_code gameKeyError;
        auto gamePath = fs::weakly_canonical(selectedItemsPath, gameKeyError);
        const std::string gameKey = gameKeyError ? selectedItemsPath : gamePath.string();
        static_cast<UnixProcessManager*>(processManager.get())->setMameGameKey(gameKey);
        if (!UnixProcessManager::finishPendingMameSaves(onFrameTick, gameKey)) {
            LOG_ERROR("Launcher", "This game's previous MAME save has not finished; launch deferred.");
            return false;
        }
    }
#endif
    if (!processManager->launch(executablePath, args, currentDirectory)) {
        LOG_ERROR("Launcher", "Execution failed for: " + executablePath);
        return false;
    }

    LiveHiScoreSessionGuard liveHiScoreSession;
    if (liveHiscores) {
        const LocalScoreQuery liveQuery{
            collectionItem->name,
            mameSoftwareIdentity ? mameSoftwareIdentity->machine : std::string(),
            mameSoftwareIdentity ? mameSoftwareIdentity->softwareList : std::string(),
            mameSoftwareIdentity ? mameSoftwareIdentity->software : std::string()
        };
        liveHiScoreSession.start(
            liveQuery, mameStorageHints, liveHiscoresPort);
    }

    // --- Wait/monitor logic ---
    if (reboot) {
        LOG_INFO("Launcher", "Reboot mode enabled. Entering simple wait until process terminates.");
        processManager->wait(0, nullptr, nullptr);  // minimal wait; no UI tick
    }
    else {
        LOG_INFO("Launcher", "Normal mode. Entering monitoring state.");

        // 6b) Helpers
        InputMonitor inputMonitor(config_);
        std::optional<RestrictorGuard> restrictorGuard;

        bool restrictorEnabled = false;
        config_.getProperty("restrictorEnabled", restrictorEnabled);
        if (!isAttractMode && restrictorEnabled &&
            currentPage && currentPage->getSelectedItem() &&
            currentPage->getSelectedItem()->ctrlType.find("4") != std::string::npos) {
            restrictorGuard.emplace(4);
        }

        // 6d) Monitor the process
        auto startTime = std::chrono::steady_clock::now();
        auto endTime = startTime;
        auto interruptionTime = startTime;
        bool userInputDetected = false;

        if (isAttractMode) {
            int timeout = config_.getInt(OPTION_ATTRACTMODELAUNCHRUNTIME, 30);
            auto attractModeInputCheck = [&inputMonitor]() {
                return inputMonitor.checkInputEvents() != InputDetectionResult::NoInput;
                };
            WaitResult result = processManager->wait(timeout, attractModeInputCheck, onFrameTick);

            if (result == WaitResult::UserInput) {
                userInputDetected = true;
                interruptionTime = std::chrono::steady_clock::now();

                if (inputMonitor.wasQuitFirstInput()) {
                    LOG_INFO("Launcher", "User interrupted attract mode with QUIT command. Terminating.");
                    processManager->terminate();
                }
                else {
                    LOG_INFO("Launcher", "User interrupted attract mode with PLAY command. Waiting for game to exit naturally.");
                    if (restrictorEnabled && currentPage && currentPage->getSelectedItem() &&
                        currentPage->getSelectedItem()->ctrlType.find("4") != std::string::npos) {
                        LOG_INFO("Launcher", "User taking over 4-way game in attract mode. Engaging restrictor.");
                        restrictorGuard.emplace(4);
                    }
                    CollectionInfoBuilder cib(config_, *retroFeInstance_.getMetaDb());
                    cib.updateLastPlayedPlaylist(currentPage->getCollection(), collectionItem, config_.getInt(OPTION_LASTPLAYEDSIZE, 10));

                    auto quitCheck = [&inputMonitor]() { return inputMonitor.checkInputEvents() == InputDetectionResult::QuitInput; };
                    processManager->wait(0, quitCheck, onFrameTick);
                    processManager->terminate();
                }
            }
            else if (result == WaitResult::Timeout) {
                LOG_INFO("Launcher", "Attract mode timeout reached. Terminating process.");
                processManager->terminate();
            }
            endTime = std::chrono::steady_clock::now();
        }
        else { // Normal mode
            LOG_INFO("Launcher", "Waiting for launched process to complete. Press quit combo to force quit.");
            auto quitCheck = [&inputMonitor, launchingNestedRetroFE, quitComboEnabled]() {
                // Nested RetroFE always owns quit regardless of config
                if (launchingNestedRetroFE) return false;

                // If quitCombo is disabled for this launcher, never treat quit as a kill signal
                if (!quitComboEnabled) return false;

                return inputMonitor.checkInputEvents() == InputDetectionResult::QuitInput;
                };
            WaitResult result = processManager->wait(0, quitCheck, onFrameTick);

            if (result == WaitResult::UserInput) {
                LOG_INFO("Launcher", "User pressed quit combo during game. Terminating process.");
                processManager->terminate();
            }
            else if (result == WaitResult::ForegroundReleased) {
                LOG_INFO("Launcher", "MAME foreground released; save completion remains supervised.");
            }
            else {
                LOG_INFO("Launcher", "Process completed naturally.");
            }
            endTime = std::chrono::steady_clock::now();
        }

        // 6e) Update stats (time tracking)
        double gameplayDuration = 0.0;
        bool trackTime = false;

        if (!isAttractMode) {
            if (!inputMonitor.wasQuitFirstInput()) {
                trackTime = true;
                gameplayDuration = std::chrono::duration<double>(endTime - startTime).count();
            }
            else {
                LOG_INFO("Launcher", "Immediate quit combo detected; not tracking gameplay time.");
            }
        }
        else if (userInputDetected) {
            if (!inputMonitor.wasQuitFirstInput()) {
                trackTime = true;
                gameplayDuration = std::chrono::duration<double>(endTime - interruptionTime).count();
                LOG_INFO("Launcher", "Attract mode interrupted to play; tracking gameplay time.");
            }
            else {
                LOG_INFO("Launcher", "Attract mode interrupted with immediate quit; not tracking time.");
            }
        }

        if (trackTime && gameplayDuration > 0) {
            LOG_INFO("Launcher", "Gameplay time recorded: " + std::to_string(gameplayDuration) + " seconds.");
            CollectionInfoBuilder cib(config_, *retroFeInstance_.getMetaDb());
            cib.updateTimeSpent(collectionItem, gameplayDuration);
        }
    }

    liveHiScoreSession.stop();

    //
    // --- STEP 7: REBOOT CHECK ---
    //

    // --- POST HOOK (fire-and-forget by default; fallback chain) ---
    {
        std::string postExe, postArgs, postCwd;
        bool postWait = false;

        bool havePost = getPropChainStr("postexecutable", postExe);
        if (havePost) {
            (void)getPropChainStr("postarguments", postArgs);
            (void)getPropChainStr("postcurrentDirectory", postCwd);
            (void)getPropChainBool("postwait", postWait);

            postExe = replaceVariables(postExe, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);
            postArgs = replaceVariables(postArgs, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);
            if (postCwd.empty()) postCwd = Utils::getDirectory(postExe);
            postCwd = replaceVariables(postCwd, selectedItemsPath, collectionItem->name, Utils::getFileName(selectedItemsPath), selectedItemsDirectory, collection);

            std::filesystem::path pExe(postExe), pCwd(postCwd);
            if (!pExe.is_absolute()) pExe = std::filesystem::path(Configuration::absolutePath) / pExe;
            if (!pCwd.is_absolute()) pCwd = std::filesystem::path(Configuration::absolutePath) / pCwd;

            std::unique_ptr<IProcessManager> postMgr;
#ifdef WIN32
            postMgr = std::make_unique<WindowsProcessManager>();
#else
            postMgr = std::make_unique<UnixProcessManager>();
#endif

            if (postWait) {
                if (postMgr->launch(pExe.string(), postArgs, pCwd.string())) {
                    postMgr->wait(0, nullptr, onFrameTick); // animate UI if desired
                    LOG_INFO("Launcher", "Post hook complete.");
                }
                else {
                    LOG_WARNING("Launcher", "Post hook failed to start: " + pExe.string());
                }
            }
            else {
                if (!postMgr->simpleLaunch(pExe.string(), postArgs, pCwd.string())) {
                    LOG_WARNING("Launcher", "Post hook failed to start: " + pExe.string());
                }
                else {
                    LOG_INFO("Launcher", "Post hook started: " + pExe.string());
                }
            }
        }
        else {
            LOG_DEBUG("Launcher", "No postexecutable configured; skipping post hook.");
        }
    }

    LOG_INFO("Launcher", "Execution completed for: " + executablePath + " with reboot flag: " + std::to_string(reboot));
    return reboot;
}

bool Launcher::runHookNoWait_(const std::string& exe, const std::string& args, const std::string& cwd) {
#ifdef WIN32
    auto pm = std::make_unique<WindowsProcessManager>();
#else
    auto pm = std::make_unique<UnixProcessManager>();
#endif
    return pm->simpleLaunch(exe, args, cwd);
}


void Launcher::startScript() {
#ifdef WIN32
	std::string exe = Utils::combinePath(Configuration::absolutePath, "start.bat");
#else
	std::string exe = Utils::combinePath(Configuration::absolutePath, "start.sh");
#endif
	if (fs::exists(exe)) {
		std::unique_ptr<IProcessManager> processManager;
#ifdef WIN32
		processManager = std::make_unique<WindowsProcessManager>();
#else
		processManager = std::make_unique<UnixProcessManager>();
#endif
		processManager->simpleLaunch(exe, "", Configuration::absolutePath);
	}
}

void Launcher::exitScript() {
#ifdef WIN32
	std::string exe = Utils::combinePath(Configuration::absolutePath, "exit.bat");
#else
	std::string exe = Utils::combinePath(Configuration::absolutePath, "exit.sh");
#endif
	if (fs::exists(exe)) {
		std::unique_ptr<IProcessManager> processManager;
#ifdef WIN32
		processManager = std::make_unique<WindowsProcessManager>();
#else
		processManager = std::make_unique<UnixProcessManager>();
#endif
		processManager->simpleLaunch(exe, "", Configuration::absolutePath);
	}
}

void Launcher::LEDBlinky(int command, std::string collection, Item* collectionItem) {
	// This entire feature is Windows-specific. On other platforms, this function is a no-op.
#ifdef WIN32
	std::string LEDBlinkyDirectory = config_.getString(OPTION_LEDBLINKYDIRECTORY);
	if (LEDBlinkyDirectory.empty()) {
		return;
	}

	std::string exe = Utils::combinePath(LEDBlinkyDirectory, "LEDBlinky.exe");
	if (!std::filesystem::exists(exe)) {
		return;
	}

	std::string args = std::to_string(command);
	bool wait = (command == 2);

	if (command == 8) {
		std::string launcherName = collectionItem->collectionInfo->launcher;
		std::string launcherFile = Utils::combinePath(Configuration::absolutePath, "collections", collectionItem->collectionInfo->name, "launchers", collectionItem->name + ".conf");
		if (std::ifstream launcherStream(launcherFile.c_str()); launcherStream.good())
		{
			std::string line;
			if (std::getline(launcherStream, line))
			{
				launcherName = line;
			}
		}
		launcherName = Utils::toLower(launcherName);
		std::string emulator = collection;
		config_.getProperty("launchers." + launcherName + ".LEDBlinkyEmulator", emulator);
		args = args + " \"" + emulator + "\"";
	}
	else if (command == 3 || command == 9) {
		std::string launcherName = collectionItem->collectionInfo->launcher;
		std::string launcherFile = Utils::combinePath(Configuration::absolutePath, "collections", collectionItem->collectionInfo->name, "launchers", collectionItem->name + ".conf");
		if (std::ifstream launcherStream(launcherFile.c_str()); launcherStream.good())
		{
			std::string line;
			if (std::getline(launcherStream, line))
			{
				launcherName = line;
			}
		}
		launcherName = Utils::toLower(launcherName);
		std::string emulator = launcherName;
		config_.getProperty("launchers." + launcherName + ".LEDBlinkyEmulator", emulator);
		if (emulator.empty()) {
			return;
		}
		args = args + " \"" + collectionItem->name + "\" \"" + emulator + "\"";
	}

	// --- Execution Logic ---
	std::unique_ptr<IProcessManager> processManager = std::make_unique<WindowsProcessManager>();

	if (wait) {
		// Launch and wait for the process to finish.
		if (processManager->launch(exe, args, LEDBlinkyDirectory)) {
			// Wait indefinitely with no special checks for input or UI updates.
			processManager->wait(0, nullptr, nullptr);
		}
		else {
			LOG_WARNING("LEDBlinky", "Failed to launch (wait mode).");
		}
	}
	else {
		// Fire-and-forget.
		if (!processManager->simpleLaunch(exe, args, LEDBlinkyDirectory)) {
			LOG_WARNING("LEDBlinky", "Failed to launch (no-wait mode).");
		}
	}

#else
    (void)command;
    (void)collection;
    (void)collectionItem;
#endif
}

bool Launcher::launcherName(std::string& launcherName, std::string collection) {
	// find the launcher for the particular item 
	if (std::string launcherKey = "collections." + collection + ".launcher"; !config_.getProperty(launcherKey, launcherName)) {
		std::stringstream ss;

		ss << "Launch failed. Could not find a configured launcher for collection \""
			<< collection
			<< "\" (could not find a property for \""
			<< launcherKey
			<< "\")";

		LOG_ERROR("Launcher", ss.str());

		return false;
	}

	std::stringstream ss;
	ss << "collections."
		<< collection
		<< " is configured to use launchers."
		<< launcherName
		<< "\"";

	LOG_DEBUG("Launcher", ss.str());

	return true;
}

bool Launcher::extensions(std::string& extensions, std::string collection) {
	if (std::string extensionsKey = "collections." + collection + ".list.extensions"; !config_.getProperty(extensionsKey, extensions)) {
		LOG_ERROR("Launcher", "No extensions specified for: " + extensionsKey);
		return false;
	}

	extensions = Utils::replace(extensions, " ", "");
	extensions = Utils::replace(extensions, ".", "");

	return true;
}

bool Launcher::collectionDirectory(std::string& directory, std::string collection) {
	std::string itemsPathValue;
	std::string mergedCollectionName;

	// find the items path folder (i.e. ROM path)
	config_.getCollectionAbsolutePath(collection, itemsPathValue);
	directory += itemsPathValue + Utils::pathSeparator;

	return true;
}

bool Launcher::findFile(std::string& foundFilePath, std::string& foundFilename, const std::string& directory, const std::string& filenameWithoutExtension, const std::string& extensions) {
	bool fileFound = false;
	std::stringstream ss(extensions);
	std::string extension;

	while (std::getline(ss, extension, ',')) {
		fs::path filePath = fs::path(directory) / (filenameWithoutExtension + "." + extension);

		if (fs::exists(filePath)) {
			foundFilePath = fs::absolute(filePath).string();
			foundFilename = extension;
			fileFound = true;
			LOG_INFO("Launcher", "File found: " + foundFilePath + " with extension: ." + extension);
			break; // Exit the loop once the file is found
		}
	}

	if (!fileFound) {
		LOG_ERROR("Launcher", "No matching files found for \"" + filenameWithoutExtension + "\" in directory \"" + directory + "\" with extensions: " + extensions);
	}

	return fileFound;
}
