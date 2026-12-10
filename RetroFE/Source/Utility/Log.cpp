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

#include "Log.h"
#include <iostream>
#include <sstream>
#include <ctime>
#include <unordered_map>
#include <unordered_set>
#include <chrono>
#include <iomanip>
#include <vector>
#include "../Database/Configuration.h"
#include "../Database/GlobalOpts.h"

std::ofstream Logger::writeFileStream_;
std::streambuf* Logger::cerrStream_ = nullptr;
std::streambuf* Logger::coutStream_ = nullptr;
std::mutex Logger::writeMutex_;
Configuration* Logger::config_ = nullptr;

bool Logger::initialize(std::string file, Configuration* config)
{
    // Configuration import may request logging after every parsed line.
    // Preserve the stream and early startup diagnostics.
    config_ = config;
    if (writeFileStream_.is_open()) return true;
    writeFileStream_.clear();
    writeFileStream_.open(file.c_str(), std::ios::out | std::ios::trunc);
    if (!writeFileStream_.is_open()) {
        return false;
    }

    // Reopen the file in append mode for subsequent writes
    writeFileStream_.close();
    writeFileStream_.open(file.c_str(), std::ios::out | std::ios::app);

    if (!writeFileStream_.is_open()) return false;
    cerrStream_ = std::cerr.rdbuf(writeFileStream_.rdbuf());
    coutStream_ = std::cout.rdbuf(writeFileStream_.rdbuf());
    config_ = config;

    return writeFileStream_.is_open();
}

void Logger::deInitialize()
{
    if (cerrStream_) { std::cerr.rdbuf(cerrStream_); cerrStream_ = nullptr; }
    if (coutStream_) { std::cout.rdbuf(coutStream_); coutStream_ = nullptr; }
    if (writeFileStream_.is_open()) writeFileStream_.close();
    config_ = nullptr;
}


void Logger::write(Zone zone, const std::string& component, const std::string& message) {
    std::scoped_lock lock(writeMutex_); // Ensures thread safety

    std::string zoneStr(zoneToString(zone));

    // --- Capture High-Resolution Time ---
    auto now = std::chrono::system_clock::now();
    auto now_time_t = std::chrono::system_clock::to_time_t(now);

    // Extract just the milliseconds remainder
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;

    struct tm const* timeinfo = std::localtime(&now_time_t);

    static char timeStr[60];
    std::strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", timeinfo);

    std::stringstream ss;
    // Format: [YYYY-MM-DD HH:MM:SS.mmm]
    ss << "[" << timeStr << "." << std::setfill('0') << std::setw(3) << now_ms.count() << "] "
        << "[" << zoneStr << "] [" << component << "] " << message << std::endl;

    auto& stream = zone == ZONE_ERROR ? std::cerr : std::cout;
    stream << ss.str();
    stream.flush();
}

bool Logger::isLevelEnabled(const std::string& zone, const std::string& component) {
    static std::once_flag initFlag;
    static std::unordered_map<std::string, bool> globalFilters;
    static std::unordered_map<std::string, std::unordered_set<std::string>> categoryFilters;
    static std::unordered_set<std::string> allEnabledCategories;
    static std::unordered_set<std::string> allExcludedCategories;
    static bool allowAll = false;
    static bool allowNone = false;
    static std::string level;

    // Preserve errors before configuration/log-file setup on stderr.
    if (!config_) return zone == "ERROR";
    // Avoid freezing filters before the log setting has been parsed.
    if (!config_->propertyExists(OPTION_LOG)) return zone == "ERROR";

    std::call_once(initFlag, []() {
        Logger::config_->getProperty(OPTION_LOG, level);

        std::stringstream ss(level);
        std::string token;
        while (std::getline(ss, token, ',')) {
            if (token.empty()) continue;
            size_t colonPos = token.find(':');

            if (token == "ALL") {
                allowAll = true;
                return;
            }
            if (token == "NONE") {
                allowNone = true;
                return;
            }

            bool isExclusion = (token[0] == '-');
            std::string logLevel = isExclusion ? token.substr(1) : token;

            if (colonPos != std::string::npos) {
                // Split by `:` to support multiple categories per level
                std::istringstream categoryStream(token);
                std::vector<std::string> parts;
                std::string part;

                while (std::getline(categoryStream, part, ':')) {
                    parts.push_back(part);
                }

                if (parts.size() > 1) {
                    std::string logLevel = parts[0];

                    if (logLevel == "ALL") {
                        for (size_t i = 1; i < parts.size(); i++) {
                            if (isExclusion) {
                                allExcludedCategories.insert(parts[i]); // Exclude all logs from this category
                            } else {
                                allEnabledCategories.insert(parts[i]); // Enable all logs for this category
                            }
                        }
                    } else {
                        for (size_t i = 1; i < parts.size(); i++) {
                            if (isExclusion) {
                                categoryFilters["-" + logLevel].insert(parts[i]); // Exclude this category
                            } else {
                                categoryFilters[logLevel].insert(parts[i]); // Enable this category
                            }
                        }
                    }
                }
            } else {
                if (isExclusion) {
                    globalFilters.erase(logLevel); // Remove from global filters
                } else {
                    globalFilters[logLevel] = true;
                }
            }
        }
        });

    // If ALL is enabled, always return true unless explicitly excluded
    if (allowAll) {
        if (allExcludedCategories.find(component) != allExcludedCategories.end()) {
            return false; // Explicitly excluded component
        }
        return true;
    }

    // If NONE is set, always return false
    if (allowNone) {
        return false;
    }

    // Check if the component is enabled for ALL levels
    if (allEnabledCategories.find(component) != allEnabledCategories.end()) {
        return true; // `ALL:component` enabled it
    }

    // Check if the log level is explicitly disabled for this category
    auto excludedIt = categoryFilters.find("-" + zone);
    if (excludedIt != categoryFilters.end()) {
        if (excludedIt->second.find(component) != excludedIt->second.end()) {
            return false; // Explicitly disabled
        }
    }

    // Check if the log level is globally enabled
    if (globalFilters.find(zone) != globalFilters.end()) {
        return true;
    }

    // Check if the log level is enabled for the specific component
    auto it = categoryFilters.find(zone);
    if (it != categoryFilters.end()) {
        if (it->second.find(component) != it->second.end()) {
            return true;  // Component-specific log level is enabled
        }
    }

    return false;
}

constexpr std::string_view Logger::zoneToString(Zone zone)
{
    switch (zone) {
    case ZONE_INFO: return "INFO";
    case ZONE_DEBUG: return "DEBUG";
    case ZONE_NOTICE: return "NOTICE";
    case ZONE_WARNING: return "WARNING";
    case ZONE_ERROR: return "ERROR";
    case ZONE_FILECACHE: return "FILECACHE";
    default: return "UNKNOWN";
    }
}