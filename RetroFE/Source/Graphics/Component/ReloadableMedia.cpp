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

#include "ReloadableMedia.h"
#include "ImageBuilder.h"
#include "VideoBuilder.h"
#include "ReloadableText.h"
#include "../ViewInfo.h"
#include "../../Video/VideoFactory.h"
#include "../../Database/Configuration.h"
#include "../../Database/GlobalOpts.h"
#include "../../Utility/Log.h"
#include "../../Utility/Utils.h"
#include "../../SDL.h"
#include <fstream>
#include <cmath>
#include <vector>
#include <iostream>

ReloadableMedia::ReloadableMedia(Configuration& config, bool systemMode, bool layoutMode, bool commonMode, [[maybe_unused]] bool menuMode, const std::string& type, const std::string& imageType,
    Page& p, int displayOffset, bool isVideo, FontManager* font, bool jukebox, int jukeboxNumLoops, int randomSelect)
    : Component(p)
    , config_(config)
    , systemMode_(systemMode)
    , layoutMode_(layoutMode)
    , commonMode_(commonMode)
    , randomSelect_(randomSelect)
    , isVideo_(isVideo)
    , FfntInst_(font)
    , type_(type)
    , displayOffset_(displayOffset)
    , imageType_(imageType)
    , jukebox_(jukebox)
    , jukeboxNumLoops_(jukeboxNumLoops) {
    allocateGraphicsMemory();
    isPlaylistDriven_ = isPlaylistDrivenType_();
}

ReloadableMedia::~ReloadableMedia() {
    // 1. Drop VRAM first
    ReloadableMedia::freeGraphicsMemory();
    // 2. Now safely destroy the child
    if (loadedComponent_ != nullptr) {
        delete loadedComponent_;
        loadedComponent_ = nullptr;
    }
}

void ReloadableMedia::enableTextureCache_(bool value) {
    useTextureCache_ = value;
}

void ReloadableMedia::enableTextFallback_(bool value) {
    textFallback_ = value;
}

bool ReloadableMedia::update(float dt) {
    // --- Force reload on playlist change for playlist-driven types ---
    if (isPlaylistDriven_) {
        const std::string curPlaylist = page.getPlaylistName();

        if (!lastPlaylistNameInit_) {
            lastPlaylistName_ = curPlaylist;
            lastPlaylistNameInit_ = true;
        }
        else if (curPlaylist != lastPlaylistName_) {
            lastPlaylistName_ = curPlaylist;

            // Force a reload even if the selected item didn't change.
            newItemSelected = true;
            newScrollItemSelected = true;
        }
    }

    const bool hadPendingReload =
        newItemSelected || (newScrollItemSelected && getMenuScrollReload());

    realizePendingMedia(false, dt, true);

    if (!hadPendingReload && loadedComponent_) {
        // Keep this in sync even when no reload happens.
        if (isPlaylistDrivenType_()) {
            loadedComponent_->playlistName = page.getPlaylistName();
        }
        loadedComponent_->update(dt);
    }

    return Component::update(dt);
}

void ReloadableMedia::pumpGraphicsPreparation() {
    // Mirror playlist-driven invalidation here too, because prep may run
    // before the normal update loop advances.
    if (isPlaylistDriven_) {
        const std::string curPlaylist = page.getPlaylistName();

        if (!lastPlaylistNameInit_) {
            lastPlaylistName_ = curPlaylist;
            lastPlaylistNameInit_ = true;
        }
        else if (curPlaylist != lastPlaylistName_) {
            lastPlaylistName_ = curPlaylist;
            newItemSelected = true;
            newScrollItemSelected = true;
        }
    }

    realizePendingMedia(true, 0.0f, false);

    if (loadedComponent_) {
        if (isPlaylistDrivenType_()) {
            loadedComponent_->playlistName = page.getPlaylistName();
        }
        loadedComponent_->pumpGraphicsPreparation();
    }
}

bool ReloadableMedia::isGraphicsReadyForFirstRender() const {
    if (!loadedComponent_) {
        return true;
    }

    return loadedComponent_->isGraphicsReadyForFirstRender();
}

void ReloadableMedia::allocateGraphicsMemory() {
    if (loadedComponent_) {
        loadedComponent_->allocateGraphicsMemory();
    }

    // NOTICE! needs to be done last to prevent flags from being missed
    Component::allocateGraphicsMemory();
}


void ReloadableMedia::freeGraphicsMemory() {
    Component::freeGraphicsMemory();
    // Just tell the child to drop its VRAM. Do NOT delete it!
    if (loadedComponent_ != nullptr) {
        loadedComponent_->freeGraphicsMemory();
    }
}


Component* ReloadableMedia::reloadTexture() {
    std::string typeLC = Utils::toLower(type_);
    Item* selectedItem = page.getSelectedItem(displayOffset_);

    if (!selectedItem) return nullptr;

    // build clone list
    std::vector<std::string> names;

    names.push_back(selectedItem->name);
    names.push_back(selectedItem->fullTitle);
    if (selectedItem->cloneof.length() > 0) {
        names.push_back(selectedItem->cloneof);
    }

    if (typeLC == "isfavorite") {
        if (selectedItem->isFavorite) {
            names.emplace_back("yes");
        }
        else {
            names.emplace_back("no");
        }
    }
    if (typeLC == "islastplayed") {
        // Get the current collection from the page
        CollectionInfo* currentCollection = page.getCollection();

        // Check if the selected item is in the lastplayed playlist of the current collection
        if (currentCollection && currentCollection->isItemInLastPlayed(selectedItem)) {
            names.emplace_back("yes");
        }
        else {
            names.emplace_back("no");
        }
    }

    if (typeLC == "ispaused") {
        if (page.isPaused()) {
            names.emplace_back("yes");
        }
        else {
            names.emplace_back("no");
        }
    }
    if (typeLC == "islocked") {
        if (page.isLocked()) {
            names.emplace_back("yes");
        }
        else {
            names.emplace_back("no");
        }
    }

    names.emplace_back("default");
    // if same playlist then use existing loaded component
    Component* foundComponent = nullptr;

    if (isVideo_) {
        for (unsigned int n = 0; n < names.size() && !foundComponent; ++n) {
            std::string basename = names[n];

            // support reloadable video based on playlist# type
            if (basename != "default" && typeLC.rfind("playlist", 0) == 0) {
                basename = page.getPlaylistName();
            }

            if (systemMode_) {
                // check the master collection for the system artifact
                foundComponent = findComponent(collectionName, type_, type_, "", true, true);

                // check the collection for the system artifact
                if (!foundComponent)
                {
                    foundComponent = findComponent(selectedItem->collectionInfo->name, type_, type_, "", true, true);
                }
            }
            else {

                // are we looking at a leaf or a submenu
                if (selectedItem->leaf) // item is a leaf 
                {

                    // check the master collection for the artifact 
                    foundComponent = findComponent(collectionName, type_, basename, "", false, true);

                    // check the collection for the artifact
                    if (!foundComponent) {
                        foundComponent = findComponent(selectedItem->collectionInfo->name, type_, basename, "", false, true);
                    }

                    // check the rom directory for the artifact
                    if (!foundComponent) {
                        foundComponent = findComponent(selectedItem->collectionInfo->name, type_, type_, selectedItem->filepath, false, true);
                    }
                }
                else // item is a submenu
                {
                    // check the master collection for the artifact 
                    foundComponent = findComponent(collectionName, type_, basename, "", false, true);

                    // check the collection for the artifact
                    if (!foundComponent) {
                        foundComponent = findComponent(selectedItem->collectionInfo->name, type_, basename, "", false, true);
                    }

                    // check the submenu collection for the system artifact
                    if (!foundComponent) {
                        foundComponent = findComponent(selectedItem->name, type_, type_, "", true, true);
                    }
                }
            }
            if (foundComponent) {
                return foundComponent;
            }
        }
    }

    // check for images, also if video could not be found (and was specified)
    for (unsigned int n = 0; n < names.size() && !foundComponent; ++n) {
        std::string basename = names[n];
        bool        defined = false;
        std::string type = type_;

        if (isVideo_) {
            typeLC = Utils::toLower(imageType_);
            type = imageType_;
        }

        if (basename == "default") {
            basename = "default";
            defined = true;
        }
        else if (typeLC == "numberbuttons") {
            basename = selectedItem->numberButtons;
            defined = true;
        }
        else if (typeLC == "numberplayers") {
            basename = selectedItem->numberPlayers;
            defined = true;
        }
        else if (typeLC == "year") {
            basename = selectedItem->year;
            defined = true;
        }
        else if (typeLC == "title") {
            basename = selectedItem->title;
            defined = true;
        }
        else if (typeLC == "developer") {
            basename = selectedItem->developer;
            defined = true;
            // Overwrite in case developer has not been specified
            if (basename == "") {
                basename = selectedItem->manufacturer;
            }
        }
        else if (typeLC == "manufacturer") {
            basename = selectedItem->manufacturer;
            defined = true;
        }
        else if (typeLC == "genre") {
            basename = selectedItem->genre;
            defined = true;
        }
        else if (typeLC == "ctrltype") {
            basename = selectedItem->ctrlType;
            defined = true;
        }
        else if (typeLC == "joyways") {
            basename = selectedItem->joyWays;
            defined = true;
        }
        else if (typeLC == "rating") {
            basename = selectedItem->rating;
            defined = true;
        }
        else if (typeLC == "score") {
            basename = selectedItem->score;
            defined = true;
        }
        else if (typeLC == "playcount") {
            basename = std::to_string(selectedItem->playCount);
            defined = true;
        }
        else if (typeLC.rfind("playlist", 0) == 0) {
            basename = page.getPlaylistName();
            defined = true;
        }
        else if (typeLC == "firstletter") {
            basename = selectedItem->fullTitle.at(0);
            defined = true;
        }
        else if (typeLC == "position" && !selectedItem->collectionInfo->items.empty()) {
            if (size_t position = page.getSelectedIndex() + 1; position == 1) {
                basename = '1';
            }
            else if (position == page.getCollectionSize()) {
                basename = std::to_string(numberOfImages_);
            }
            else {
                basename = std::to_string(static_cast<int>(std::ceil(static_cast<float>(position) / static_cast<float>(page.getCollectionSize()) * static_cast<float>(numberOfImages_))));
            }
            defined = true;
        }

        if (!selectedItem->leaf) // item is not a leaf
        {
            (void)config_.getProperty("collections." + selectedItem->name + "." + type, basename);
        }

        if (!defined || config_.getBool(OPTION_OVERWRITEXML, false)) // No basename was found yet; check the info in stead
        {
            std::string basename_tmp;
            selectedItem->getInfo(type, basename_tmp);
            if (basename_tmp != "")
            {
                basename = basename_tmp;
            }
        }

        Utils::replaceSlashesWithUnderscores(basename);

        // ability to randomly select image/video
        if (randomSelect_) {
            int randImage = 1 + rand() % randomSelect_;
            basename = basename + " - " + std::to_string(randImage);
        }

        if (systemMode_) {
            // check the master collection for the system artifact 
            foundComponent = findComponent(collectionName, type, type, "", true, false);

            // check collection for the system artifact
            if (!foundComponent) {
                foundComponent = findComponent(selectedItem->collectionInfo->name, type, type, "", true, false);
            }

            // check selected item that's a collection
            if (!foundComponent && !selectedItem->leaf) {
                foundComponent = findComponent(selectedItem->name, type, type, "", true, false);
            }
        }
        else {
            // are we looking at a leaf or a submenu
            if (selectedItem->leaf) // item is a leaf 
            {
                // check the master collection for the artifact
                foundComponent = findComponent(collectionName, type, basename, "", false, false);

                // check the collection for the artifact
                if (!foundComponent) {
                    foundComponent = findComponent(selectedItem->collectionInfo->name, type, basename, "", false, false);
                }

                // check the rom directory for the artifact
                if (!foundComponent) {
                    foundComponent = findComponent(selectedItem->collectionInfo->name, type, type, selectedItem->filepath, false, false);
                }
            }
            else // item is a submenu
            {
                // check the master collection for the artifact 
                foundComponent = findComponent(collectionName, type, basename, "", false, false);

                // check the collection for the artifact
                if (!foundComponent) {
                    foundComponent = findComponent(selectedItem->collectionInfo->name, type, basename, "", false, false);
                }

                // check the submenu collection for the system artifact
                if (!foundComponent) {
                    foundComponent = findComponent(selectedItem->name, type, type, "", true, false);
                }
            }
        }

        if (foundComponent != nullptr) {
            return foundComponent;
        }
    }

    // if image and artwork was not specified, fall back to displaying text
    if (!foundComponent && textFallback_) {
        return new Text(selectedItem->fullTitle, page, FfntInst_, baseViewInfo.Monitor);
    }
    return foundComponent;
}

void ReloadableMedia::realizePendingMedia(bool allowChildPump, float dt, bool allowChildUpdate) {
    if (newItemSelected || (newScrollItemSelected && getMenuScrollReload())) {

        newItemSelected = false;
        newScrollItemSelected = false;

        Component* foundComponent = reloadTexture();
        if (foundComponent) {
            foundComponent->playlistName = page.getPlaylistName();
            foundComponent->allocateGraphicsMemory();

            if (allowChildPump) {
                foundComponent->pumpGraphicsPreparation();
            }

            baseViewInfo.ImageWidth = foundComponent->baseViewInfo.ImageWidth;
            baseViewInfo.ImageHeight = foundComponent->baseViewInfo.ImageHeight;

            if (allowChildUpdate) {
                foundComponent->update(dt);
            }

            if (foundComponent != loadedComponent_) {
                delete loadedComponent_;
                loadedComponent_ = foundComponent;
            }
        }
        else {
            delete loadedComponent_;
            loadedComponent_ = nullptr;
        }
    }
}

Component* ReloadableMedia::findComponent(
    const std::string& collection,
    const std::string& type,
    const std::string& basename,
    std::string_view filepath,
    bool systemMode,
    bool isVideo) {
    std::string imagePath;
    Component* component = nullptr;
    VideoBuilder videoBuild{};
    ImageBuilder imageBuild{};

    if (filepath != "") {
        imagePath = filepath;
    }
    else {
        // check the system folder
        if (layoutMode_) {
            // check if collection's assets are in a different theme
            std::string layoutName;
            config_.getProperty("collections." + collection + ".layout", layoutName);
            if (layoutName == "") {
                layoutName = config_.getString(OPTION_LAYOUT);
            }
            if (commonMode_) {
                imagePath = Utils::combinePath(Configuration::absolutePath, "layouts", layoutName, "collections", "_common");
            }
            else {
                imagePath = Utils::combinePath(Configuration::absolutePath, "layouts", layoutName, "collections", collection);
            }
            if (systemMode)
                imagePath = Utils::combinePath(imagePath, "system_artwork");
            else
                imagePath = Utils::combinePath(imagePath, "medium_artwork", type);
        }
        else {
            if (commonMode_) {
                imagePath = Utils::combinePath(Configuration::absolutePath, "collections", "_common");
                if (systemMode)
                    imagePath = Utils::combinePath(imagePath, "system_artwork");
                else
                    imagePath = Utils::combinePath(imagePath, "medium_artwork", type);
            }
            else {
                config_.getMediaPropertyAbsolutePath(collection, type, systemMode, imagePath);
            }
        }
    }

    // if file already loaded, don't load again
    const std::vector<std::string>& extensions = isVideo ? ReloadableMedia::videoExtensions : ReloadableMedia::imageExtensions;

    std::string foundFilePath;
    bool fileExists = false;

    if (!imagePath.empty()) {
        fileExists = Utils::findMatchingFile(Utils::combinePath(imagePath, basename), extensions, foundFilePath);
    }

    if (fileExists) {
        // 1. The Super-Fast Path: It's the exact same file we are already showing
        if (loadedComponent_ != nullptr && foundFilePath == loadedComponent_->filePath()) {
            return loadedComponent_;
        }

        // 2. THE HOT-SWAP (The Heap Churn Fix)
        // If we found a new Image file, and our current component is an Image, DO NOT create a new one.
        if (!isVideo && loadedComponent_ != nullptr) {
            if (auto* imgComp = dynamic_cast<Image*>(loadedComponent_)) {
                imgComp->recycleAsImage(foundFilePath, "");
                return imgComp;
            }
        }

        // 3. The Slow Path (Fallback if we switch from Text to Image, or create for the first time)
        if (isVideo) {
            if (jukebox_)
                component = videoBuild.createVideo(imagePath, page, basename, baseViewInfo.Monitor, jukeboxNumLoops_);
            else
                component = videoBuild.createVideo(imagePath, page, basename, baseViewInfo.Monitor);
        }
        else {
            component = imageBuild.CreateImage(imagePath, page, basename, baseViewInfo.Monitor, baseViewInfo.Additive, useTextureCache_);
        }

        return component;
    }

    return nullptr;
}

bool ReloadableMedia::isPlaylistDrivenType_() const {
    const std::string typeLC = Utils::toLower(type_);
    if (typeLC.rfind("playlist", 0) == 0) {
        return true;
    }

    // If this ReloadableMedia is "video with image fallback", the *imageType_*
    // might be the playlist-driven one.
    if (isVideo_) {
        const std::string imageTypeLC = Utils::toLower(imageType_);
        if (imageTypeLC.rfind("playlist", 0) == 0) {
            return true;
        }
    }

    return false;
}


bool ReloadableMedia::appendRenderState(uint64_t& hash) const {
    if (quantizeAlpha8(baseViewInfo.Alpha) == 0 && quantizeAlpha8(baseViewInfo.BackgroundAlpha) == 0) {
        hashMixU64(hash, 0x524d45445f484944ULL); // hidden ReloadableMedia
        hashMixU64(hash, static_cast<uint64_t>(baseViewInfo.Layer));
        return true;
    }
    hashMixU64(hash, 2ULL);
    hashMixU64(hash, reinterpret_cast<uintptr_t>(loadedComponent_));
    hashCommonViewInfo(hash, baseViewInfo);
    if (!loadedComponent_) {
        return true;
    }
    return loadedComponent_->appendRenderState(hash);
}

std::string_view ReloadableMedia::filePath() {
    if (loadedComponent_ != nullptr) {
        return loadedComponent_->filePath();
    }
    return "";
}

void ReloadableMedia::draw() {
    Component::draw();

    if (loadedComponent_) {
        baseViewInfo.ImageHeight = loadedComponent_->baseViewInfo.ImageHeight;
        baseViewInfo.ImageWidth = loadedComponent_->baseViewInfo.ImageWidth;
        loadedComponent_->baseViewInfo = baseViewInfo;
        if (baseViewInfo.Alpha > 0.0f)
            loadedComponent_->draw();
    }
}


bool ReloadableMedia::isJukeboxPlaying() {
    if (jukebox_ && loadedComponent_)
        return loadedComponent_->isPlaying();
    else
        return false;
}


void ReloadableMedia::skipForward() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->skipForward();
}


void ReloadableMedia::skipBackward() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->skipBackward();
}


void ReloadableMedia::skipForwardp() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->skipForwardp();
}


void ReloadableMedia::skipBackwardp() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->skipBackwardp();
}


void ReloadableMedia::pause() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->pause();
}


void ReloadableMedia::restart() {
    if (jukebox_ && loadedComponent_)
        loadedComponent_->restart();
}


unsigned long long ReloadableMedia::getCurrent() {
    if (jukebox_ && loadedComponent_)
        return loadedComponent_->getCurrent();
    else
        return 0;
}


unsigned long long ReloadableMedia::getDuration() {
    if (jukebox_ && loadedComponent_)
        return loadedComponent_->getDuration();
    else
        return 0;
}


bool ReloadableMedia::isPaused() {
    if (jukebox_ && loadedComponent_)
        return loadedComponent_->isPaused();
    else
        return false;
}

