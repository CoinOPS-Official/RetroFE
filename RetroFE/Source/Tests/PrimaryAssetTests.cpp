#include "../Graphics/Page.h"
#include "../Graphics/Component/Component.h"
#include "../Database/Configuration.h"
#include <iostream>
#include <filesystem>
#include <SDL3_image/SDL_image.h>
#include "../Graphics/Component/Image.h"
#include "../Utility/Log.h"
#include <stdexcept>

struct Counts { int freed=0,allocated=0,updated=0,pumped=0,drawn=0; };
class Probe final : public Component {
public:
    Probe(Page& page, int monitor, Counts& counts) : Component(page), counts_(counts) {
        baseViewInfo.Monitor=monitor; baseViewInfo.Layer=0;
    }
    void freeGraphicsMemory() override { ++counts_.freed; }
    void allocateGraphicsMemory() override { ++counts_.allocated; }
    bool update(float) override { ++counts_.updated; return false; }
    void pumpGraphicsPreparation() override { ++counts_.pumped; }
    bool isGraphicsReadyForFirstRender() const override { return baseViewInfo.Monitor != 0; }
    void draw() override { ++counts_.drawn; }
private:
    Counts& counts_;
};
void check(bool ok,const char* what) { if (!ok) throw std::runtime_error(what); }

void graphicsCacheChecks() {
    Configuration config;
    config.setProperty("SDLRenderDriver",std::string("opengles2"));
    config.setProperty("screenOrder",std::string("0,1"));
    config.setProperty("numScreens",2);
    config.setProperty("layoutScaleMode",std::string("stretch"));
    config.setProperty("vSync",false);
    for(int monitor=0;monitor<2;++monitor) {
        config.setProperty("horizontal"+std::to_string(monitor),64);
        config.setProperty("vertical"+std::to_string(monitor),64);
        config.setProperty("fullscreen"+std::to_string(monitor),false);
    }
    Logger::initialize("primary-assets-graphics.log",&config);
    check(SDL::initialize(config) && SDL::getScreenCount()==2,"two graphics outputs");
    const auto path=std::filesystem::temp_directory_path()/("primary-asset-cache-"+std::to_string(SDL_GetTicksNS())+".png");
    auto writeImage=[&] {
        auto* surface=SDL_CreateSurface(16,16,SDL_PIXELFORMAT_RGBA32);
        check(surface!=nullptr,"create image fixture");
        check(SDL_FillSurfaceRect(surface,nullptr,SDL_MapSurfaceRGBA(surface,255,0,0,255)),"fill image fixture");
        check(IMG_SavePNG(surface,path.string().c_str()),"save image fixture");
        SDL_DestroySurface(surface);
    };
    writeImage();
    {
        Page page(config,64,64);
        Image main(path.string(),"",page,0,false,true),secondary(path.string(),"",page,1,false,true);
        auto load=[&](Image& image) {
            image.allocateGraphicsMemory();
            Image::waitForAsyncLoads();
            image.pumpGraphicsPreparation();
            image.baseViewInfo.Width=64;image.baseViewInfo.Height=64;
        };
        auto isRed=[&](Image& image,int monitor) {
            auto* renderer=SDL::getRenderer(monitor);
            SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
            image.draw();
            auto* pixels=SDL_RenderReadPixels(renderer,nullptr);check(pixels!=nullptr,"read rendered image");
            auto* rgba=SDL_ConvertSurface(pixels,SDL_PIXELFORMAT_RGBA32);check(rgba!=nullptr,"convert rendered image");
            auto* pixel=static_cast<unsigned char*>(rgba->pixels)+(rgba->h/2)*rgba->pitch+(rgba->w/2)*4;
            const bool red=pixel[0]>200 && pixel[1]<30 && pixel[2]<30;
            SDL_DestroySurface(rgba);SDL_DestroySurface(pixels);
            return red;
        };
        load(main);load(secondary);
        check(isRed(main,0) && isRed(secondary,1),"both monitor caches render original artwork");
        for(int cycle=0;cycle<3;++cycle) {
            page.suspendGraphicsForMonitor(0);
            main.freeGraphicsMemory();Image::cleanupTextureCache(0);
            std::filesystem::remove(path);
            load(main);
            check(!isRed(main,0),"primary cache must really be evicted");
            secondary.freeGraphicsMemory();load(secondary);
            check(isRed(secondary,1),"secondary cache must survive primary eviction");
            main.freeGraphicsMemory();writeImage();
            load(main);check(!isRed(main,0),"suspended primary must not reload even when artwork is available");
            page.resumeGraphicsForMonitor(0);load(main);
            check(isRed(main,0) && isRed(secondary,1),"primary reallocation restores artwork without disturbing secondary");
        }
        main.freeGraphicsMemory();secondary.freeGraphicsMemory();
    }
    std::filesystem::remove(path);
    Image::cleanupTextureCache();Image::shutdownAsyncIO();
    check(SDL::deInitialize(true),"graphics shutdown");
    Logger::deInitialize();
    std::cout<<"Two-output image cache eviction and reallocation: three cycles pass\n";
}

int main(int argc,char**) {
    try {
        Configuration config;
        Page page(config,64,64);
        Counts main,secondary;
        page.addComponent(new Probe(page,0,main));
        page.addComponent(new Probe(page,1,secondary));
        check(!page.isGraphicsReadyForFirstRender(),"primary readiness should participate");
        for(int cycle=0;cycle<3;++cycle) {
            check(page.suspendGraphicsForMonitor(0),"first suspension");
            check(!page.suspendGraphicsForMonitor(0),"suspension must be idempotent");
            check(main.freed==cycle+1 && secondary.freed==0,"release only primary");
            check(page.isGraphicsReadyForFirstRender(),"suspended primary must not block secondary readiness");
            page.updateReloadables(0);
            page.pumpGraphicsPreparation();
            page.draw(0);page.draw(1);
            check(main.updated==0 && main.pumped==0 && main.drawn==0,"suspended primary must stay inactive");
            check(secondary.updated==cycle+1 && secondary.pumped==cycle+1 && secondary.drawn==cycle+1,"secondary must continue");
            page.resumeGraphicsForMonitor(0);
            page.resumeGraphicsForMonitor(0);
            check(!page.isGraphicsSuspended(0) && main.allocated==cycle+1 && secondary.allocated==0,"restore only primary once");
        }
        check(page.suspendGraphicsForMonitor(1),"generic monitor selection");
        check(secondary.freed==1,"secondary can be selected independently");
        page.resumeGraphicsForMonitor(1,false);
        check(!page.isGraphicsSuspended(1) && secondary.allocated==0,"dormant page resumes without eager allocation");
        check(!page.suspendGraphicsForMonitor(-1),"invalid monitor rejected");
        page.deInitialize();
        if(argc>1) graphicsCacheChecks();
        std::cout<<"Primary asset lifecycle: repeated release/restore, secondary continuity, readiness and dormant pages pass\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
