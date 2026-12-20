#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#if defined(__linux__)
#include <unistd.h>
#endif

// Current-boot reservations are shared by setup, Config and RetroFE. The
// original four-line file remains an active-path snapshot for emulator launch.
class ControllerSlots {
public:
    static constexpr unsigned Count = 4;

    static std::string identity(const std::string& path, const std::string& sysfs = "/sys/class") {
#if defined(__linux__)
        const auto name = std::filesystem::path(path).filename().string();
        if (path.rfind("/dev/input/", 0) == 0) {
            const auto base = sysfs + "/input/" + name + "/device/";
            auto uniq = readLine(base + "uniq");
            if (!uniq.empty()) return "uniq:" + lower(uniq);
            const auto phys = readLine(base + "phys");
            if (!phys.empty()) return "phys:" + phys + "|" + readLine(base + "id/vendor") + ":" + readLine(base + "id/product");
        } else if (path.rfind("/dev/hidraw", 0) == 0) {
            std::ifstream input(sysfs + "/hidraw/" + name + "/device/uevent");
            std::string line, uniq, phys, id;
            while (std::getline(input, line)) {
                if (line.rfind("HID_UNIQ=", 0) == 0) uniq = line.substr(9);
                if (line.rfind("HID_PHYS=", 0) == 0) phys = line.substr(9);
                if (line.rfind("HID_ID=", 0) == 0) id = line.substr(7);
            }
            if (!uniq.empty()) return "uniq:" + lower(uniq);
            if (!phys.empty()) return "phys:" + phys + "|" + id;
        }
#endif
        return path.empty() ? "" : "path:" + path;
    }

    void initialize(bool gamepads, const std::vector<std::string>& present) {
        paths_ = {}; keys_ = {}; names_ = {}; file_.clear();
#if defined(__linux__)
        const char* explicitDir = std::getenv("COINOPS_CONTROLLER_SLOTS_DIR");
        const char* xdg = std::getenv("XDG_RUNTIME_DIR");
        std::string directory = explicitDir ? explicitDir : "";
        const std::string userDir = "/run/user/" + std::to_string(getuid());
        std::error_code error;
        if (directory.empty() && std::filesystem::is_directory(userDir, error)) directory = userDir;
        if (directory.empty() && xdg) directory = xdg;
        if (!directory.empty() && directory.front() == '/')
            file_ = directory + (gamepads ? "/coinops-gamepad-slots" : "/coinops-joystick-slots");
#endif
        std::ifstream reservations(file_ + ".reservations");
        std::string line;
        std::array<std::string, Count> records{};
        bool valid = bool(std::getline(reservations, line)) && line == Version;
        for (auto& record : records) valid = bool(std::getline(reservations, record)) && valid;
        if (valid) {
            for (unsigned i = 0; i < Count; ++i) {
                auto tab = records[i].find('\t');
                const auto key = records[i].substr(0, tab);
                if (key.empty() || std::find(keys_.begin(), keys_.end(), key) != keys_.end()) continue;
                keys_[i] = key;
                if (tab != std::string::npos) names_[i] = records[i].substr(tab + 1);
            }
        } else {
            // Import active assignments made by earlier versions.
            std::ifstream input(file_);
            for (unsigned i = 0; i < Count && std::getline(input, line); ++i)
                if (!line.empty() && std::find(present.begin(), present.end(), line) != present.end()) keys_[i] = identity(line);
        }
        // Restore known devices before allocating any new ones.
        for (const auto& path : present) {
            const auto key = identity(path);
            auto known = std::find(keys_.begin(), keys_.end(), key);
            if (!key.empty() && known != keys_.end()) paths_[known - keys_.begin()] = path;
        }
        std::array<unsigned, Count> none{};
        for (const auto& path : present) claim(path.c_str(), none);
        save();
    }

    template<typename IDs>
    unsigned claim(const char* devicePath, const IDs& occupied, const char* deviceName = nullptr) {
        return claimWithReason(devicePath, occupied, deviceName).slot;
    }

    struct ClaimResult {
        unsigned slot;
        const char* error = nullptr;
    };

    template<typename IDs>
    ClaimResult claimWithReason(const char* devicePath, const IDs& occupied, const char* deviceName = nullptr) {
        const std::string path = devicePath ? devicePath : "";
        const auto key = identity(path);
        if (!key.empty()) {
            auto known = std::find(keys_.begin(), keys_.end(), key);
            if (known != keys_.end()) {
                unsigned slot = unsigned(known - keys_.begin());
                if (!occupied[slot]) {
                    paths_[slot] = path;
                    if (deviceName) names_[slot] = clean(deviceName);
                    save(); return {slot};
                }
                return {Count, "controller identity already in use by a connected device"};
            }
        }
        for (unsigned i = 0; i < Count; ++i) {
            if (!occupied[i] && keys_[i].empty()) {
                paths_[i] = path; keys_[i] = key;
                names_[i] = deviceName ? clean(deviceName) : "";
                save(); return {i};
            }
        }
        // A disconnected player keeps their reservation for reconnection.
        for (unsigned i = 0; i < Count; ++i) {
            if (!occupied[i]) return {Count, "no free slot (disconnected controllers still have reservations)"};
        }
        return {Count, "all controller slots are occupied"};
    }

    void release(unsigned slot) {
        // A disconnect releases only the live path, never the player's identity.
        if (slot < Count) { paths_[slot].clear(); save(); }
    }

private:
    static constexpr const char* Version = "coinops-controller-reservations-v1";
    static std::string readLine(const std::string& path) {
        std::ifstream file(path); std::string line; std::getline(file, line); return line;
    }
    static std::string lower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); }); return value;
    }
    static std::string clean(std::string value) {
        for (auto& c : value) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        return value;
    }
    static bool write(const std::string& file, const std::string& text) {
        const std::string temporary = file + ".retrofe.tmp";
        std::ofstream output(temporary, std::ios::trunc);
        if (!output) return false;
        output << text; output.close();
        if (output && std::rename(temporary.c_str(), file.c_str()) == 0) return true;
        std::remove(temporary.c_str()); return false;
    }
    void save() const {
        if (file_.empty()) return;
        std::string metadata = std::string(Version) + '\n', active;
        for (unsigned i = 0; i < Count; ++i) {
            metadata += clean(keys_[i]) + '\t' + clean(names_[i]) + '\n';
            active += paths_[i] + '\n';
        }
        if (write(file_ + ".reservations", metadata)) write(file_, active);
    }
    std::array<std::string, Count> paths_{}, keys_{}, names_{};
    std::string file_;
};
