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
#include "CollectionInfo.h"
#include "Item.h"
#include "../Database/Configuration.h"
#include "../Database/GlobalOpts.h"
#include "../Utility/Utils.h"
#include "ItemSort.h"
#include "../Utility/Log.h"
#include <sstream>
#include <fstream>
#include <algorithm>
#include <exception>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include <Windows.h>
#endif

#if defined(__linux) || defined(__APPLE__)
#include <errno.h>
#include <cstring>
#endif

CollectionInfo::CollectionInfo(
    Configuration& c,
    const std::string& name,
    const std::string& listPath,
    const std::string& extensions,
    const std::string& metadataType,
    const std::string& metadataPath)
    : name(name)
    , listpath(listPath)
    , saveRequest(false)
    , metadataType(metadataType)
    , menusort(true)
    , subsSplit(false)
    , hasSubs(false)
    , sortDesc(false)
    , conf_(c)  // Initialize conf_ last
    , metadataPath_(metadataPath)
    , extensions_(extensions)
{
}

CollectionInfo::~CollectionInfo() {
    for (auto& entry : playlists) {
        if (entry.second != nullptr && entry.second != &items) {
            delete entry.second;
        }
        entry.second = nullptr; // <--- The Fix: Neutralize the pointer
    }
    playlists.clear();

    // Do NOT delete the Item* pointers here! 
    // They are owned and deleted by MetadataDatabase/CollectionInfoBuilder.
    items.clear();
}

const std::string& CollectionInfo::getPlaylistTitle(const std::string& id) const {
    const auto title = playlistTitles.find(id);
    return title != playlistTitles.end() ? title->second : id;
}

void CollectionInfo::configureFavoritesFilter()
{
    std::string setting;
    favoritesFilterActive_ = conf_.getProperty("collections." + name + ".favoritesFilterPlaylists", setting) && !setting.empty();
    completeFavorites_.clear();
    allowedFavorites_.clear();
    if (!favoritesFilterActive_) return;
    auto* visible = playlists["favorites"];
    if (!visible) return;
    completeFavorites_ = *visible;
    std::vector<std::string> sources;
    Utils::listToVector(setting, sources, ',');
    for (auto id : sources) {
        id = Configuration::trimEnds(id);
        const auto found = playlists.find(id);
        if (found == playlists.end() || !found->second) continue;
        for (const auto* item : *found->second)
            allowedFavorites_.emplace(item->collectionInfo->name, item->name);
    }
    visible->erase(std::remove_if(visible->begin(), visible->end(), [&](const Item* item) {
        return !allowedFavorites_.contains({item->collectionInfo->name, item->name});
    }), visible->end());
    LOG_INFO("Collection", "Favorites view for " << name << ": " << visible->size() << " visible, " << completeFavorites_.size() << " saved");
}

void CollectionInfo::reconcileFavorites(Item* removed)
{
    // The view may omit saved favorites. Only an explicit remove deletes from
    // the backing list; additions merge by collection and ROM identity.
    auto identity = [](const Item* item) { return std::pair{item->collectionInfo->name, item->name}; };
    if (removed) {
        const auto key = identity(removed);
        completeFavorites_.erase(std::remove_if(completeFavorites_.begin(), completeFavorites_.end(),
            [&](const Item* item) { return identity(item) == key; }), completeFavorites_.end());
    }
    auto& visible = *playlists["favorites"];
    for (auto* item : visible) {
        const auto key = identity(item);
        if (std::none_of(completeFavorites_.begin(), completeFavorites_.end(),
                [&](const Item* saved) { return identity(saved) == key; }))
            completeFavorites_.push_back(item);
    }
    visible.erase(std::remove_if(visible.begin(), visible.end(), [&](const Item* item) {
        return !allowedFavorites_.contains(identity(item));
    }), visible.end());
}

bool CollectionInfo::saveFavorites(Item* removed)
{
    bool retval = true;
    if(saveRequest && name != "") {
        std::string playlistCollectionName = name;
        bool globalFavLast = conf_.getBool(OPTION_GLOBALFAVLAST, false);
        if (globalFavLast) {
            playlistCollectionName = "Favorites";
        }
        std::string dir  = Utils::combinePath(Configuration::absolutePath, "collections", playlistCollectionName, "playlists");
        std::string file = Utils::combinePath(Configuration::absolutePath, "collections", playlistCollectionName, "playlists", "favorites.txt");
        LOG_INFO("Collection", "Saving favorites " + file);

        std::ofstream filestream;
        try {
            // Create playlists directory if it does not exist yet.
            struct stat info;
            if ( stat( dir.c_str(), &info ) != 0 )
            {
#if defined(_WIN32) && !defined(__GNUC__)
                if(!CreateDirectory(dir.c_str(), nullptr))
                {
                    if(ERROR_ALREADY_EXISTS != GetLastError())
                    {
                        LOG_WARNING("Collection", "Could not create directory " + dir);
                        return false;
                    }
                }
#else 
#if defined(__MINGW32__)
                if(mkdir(dir.c_str()) == -1)
#else
                if(mkdir(dir.c_str(), 0755) == -1)
#endif        
                {
                    LOG_WARNING("Collection", "Could not create directory " + dir);
                    return false;
                }
#endif
            }
            else if ( !(info.st_mode & S_IFDIR) ) {
                LOG_WARNING("Collection", dir + " exists, but is not a directory.");
                return false;
            }
            std::vector<Item*> saveitems;
            if (favoritesFilterActive_) reconcileFavorites(removed);
            const auto* savedFavorites = favoritesFilterActive_ ? &completeFavorites_ : playlists["favorites"];
            auto it = savedFavorites->begin();
            while (it != savedFavorites->end()) {
                saveitems.push_back(*it);
                it++;
            }

            if (globalFavLast && name != "Favorites") {
                std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>> existing;

                // remove from favorites file
                if (removed != nullptr) {
                    std::vector <std::string> remaining;
                    std::ifstream includeStream(file.c_str());
                    std::string line;
                    std::string collectionName;
                    std::string itemName;
                    while (std::getline(includeStream, line)) {
                        line = Utils::filterComments(line);
                        if (!line.empty() && line != "_" + removed->collectionInfo->name + ":" + removed->name) {
                            remaining.push_back(line);
                        }
                    }
                    filestream.open(file.c_str());
                    auto it = remaining.begin();
                    while (it != remaining.end()) {
                        filestream << (*it) << std::endl;
                        it++;
                    }
                    filestream.close();

                    return true;
                }

                // add to favorites file
                // make lookup of existing by collection to only add unique entries
                // and check if a game has been removed for that collection
                std::ifstream includeStream(file.c_str());
                std::string line;
                std::string collectionName;
                std::string itemName;
                while (std::getline(includeStream, line)) {
                    line = Utils::filterComments(line);
                    if (!line.empty()){
                        if (line.at(0) == '_') { // name consists of _<collectionName>:<itemName>
                            line.erase(0, 1); // Remove _
                            size_t position = line.find(":");
                            if (position != std::string::npos) {
                                collectionName = line.substr(0, position);
                                itemName = line.erase(0, position + 1);
                            }
                        }
                        existing[collectionName][itemName] = itemName;
                    }
                }
                auto it = saveitems.begin();
                while (it != saveitems.end()) {
                    if (existing.find((*it)->collectionInfo->name) != existing.end() &&
                        existing[(*it)->collectionInfo->name].find((*it)->name) != existing[(*it)->collectionInfo->name].end()) {
                        // exists so don't add to file
                        it = saveitems.erase(it);
                    }
                    else {
                        it++;
                    }                    
                }
            
                filestream.open(file.c_str(), std::ios_base::app);
            }
            else {
                filestream.open(file.c_str());
            }
            
            for(auto it = saveitems.begin(); it != saveitems.end(); it++) {
                if ((*it)->collectionInfo->name == (*it)->name) {
                    filestream << (*it)->name << std::endl;
                }
                else {
                    filestream << "_" << (*it)->collectionInfo->name << ":" << (*it)->name << std::endl;
                }
            }

            filestream.close();
        }
        catch(std::exception &)
        {
            LOG_ERROR("Collection", "Save favorites failed: " + file);
            retval = false;
        }
    }
    
    return retval;
}


std::string CollectionInfo::settingsPath() const
{
    return Utils::combinePath(Configuration::absolutePath, "collections", name);
}


void CollectionInfo::extensionList(std::vector<std::string> &extensionlist) const
{
    std::istringstream ss(extensions_);
    std::string token;

    while(std::getline(ss, token, ',')) {
        token = Utils::trimEnds(token);
    	extensionlist.push_back(token);
    }
}

std::string CollectionInfo::lowercaseName() const
{
    std::string lcstr = name;
    std::transform(lcstr.begin(), lcstr.end(), lcstr.begin(), ::tolower);
    return lcstr;
}

void CollectionInfo::addSubcollection(CollectionInfo *newinfo)
{
    items.insert(items.begin(), newinfo->items.begin(), newinfo->items.end());
}

void CollectionInfo::sortPlaylistByName(const std::string& playlistName) {
    auto it = playlists.find(playlistName);
    if (it == playlists.end() || !it->second || it->second == &items) return;

    std::string sortTypeLocal = Item::validSortType(playlistName) ? playlistName : "";
    auto& vec = *it->second;
    sortItemsByKeys(vec, sortTypeLocal, menusort);
}

void CollectionInfo::sortItems()
{
    sortItemsByKeys(items, "", menusort);
}


void CollectionInfo::sortPlaylists()
{
    std::vector<Item *> const *allItems = &items;
    std::vector<Item *> toSortItems;

    for ( auto itP = playlists.begin( ); itP != playlists.end( ); itP++ ) {
        if ( itP->second != allItems ) {
            // temporarily set collection info's sortType so search has access to it
            sortType = Item::validSortType(itP->first) ? itP->first : "";
            sortItemsByKeys(*itP->second, sortType, menusort);
        }
    }
    sortType = "";
}

bool CollectionInfo::isItemInLastPlayed(const Item* selectedItem) {
    // Check if 'lastplayed' playlist exists in this collection
    auto it = this->playlists.find("lastplayed");
    if (it != this->playlists.end()) {
        // Get the vector of Item* for 'lastplayed'
        std::vector<Item*>* lastPlayedList = it->second;

        // Iterate through the vector of Item*
        for (const auto& playedItem : *lastPlayedList) {
            // Compare by name and collectionInfo directly
            if (playedItem->name == selectedItem->name &&
                playedItem->collectionInfo->name == selectedItem->collectionInfo->name) {
                return true;  // Item is in the 'lastplayed' playlist
            }
        }
    }
    return false;  // Item is not in the 'lastplayed' playlist
}
