#include "../SDL.h"
#include "../Database/Configuration.h"
#include "../Utility/Log.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

void check(bool value,const std::string& message) { if(!value)throw std::runtime_error(message); }
void renderPattern(int monitor,const std::string& expected) {
    auto* renderer=SDL::getRenderer(monitor);check(renderer!=nullptr,"renderer");
    auto* surface=SDL_CreateSurface(100,25,SDL_PIXELFORMAT_RGBA32);check(surface!=nullptr,"surface");
    SDL_FillSurfaceRect(surface,nullptr,SDL_MapSurfaceRGBA(surface,0,255,0,255));
    SDL_Rect left{0,0,20,25},right{80,0,20,25};
    SDL_FillSurfaceRect(surface,&left,SDL_MapSurfaceRGBA(surface,255,0,0,255));
    SDL_FillSurfaceRect(surface,&right,SDL_MapSurfaceRGBA(surface,0,0,255,255));
    auto* texture=SDL_CreateTextureFromSurface(renderer,surface);SDL_DestroySurface(surface);check(texture!=nullptr,"texture");
    SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
    ViewInfo style;style.Monitor=monitor;style.Width=100;style.Height=25;style.ImageWidth=100;style.ImageHeight=25;
    SDL_FRect dest{0,0,100,25};
    check(SDL::renderCopyF(texture,1,nullptr,&dest,style,100,25),"render pattern");
    SDL::drawFitBars(monitor,100,25);
    auto* pixels=SDL_RenderReadPixels(renderer,nullptr);check(pixels!=nullptr,"pixels");
    auto* rgba=SDL_ConvertSurface(pixels,SDL_PIXELFORMAT_RGBA32);check(rgba!=nullptr,"rgba");
    auto color=[&](float x,float y) {
        int px=std::clamp(int(rgba->w*x),0,rgba->w-1),py=std::clamp(int(rgba->h*y),0,rgba->h-1);
        auto* p=static_cast<unsigned char*>(rgba->pixels)+py*rgba->pitch+px*4;
        if(p[0]>200 && p[1]<30 && p[2]<30)return 'r';
        if(p[1]>200 && p[0]<30 && p[2]<30)return 'g';
        if(p[2]>200 && p[0]<30 && p[1]<30)return 'b';
        if(p[0]<30 && p[1]<30 && p[2]<30)return 'k';
        return '?';
    };
    std::string actual{color(.5f,.05f),color(.05f,.5f),color(.5f,.5f),color(.95f,.5f)};
    const std::string wanted=expected=="fit"?"krgb":expected=="fill"?"gggg":"grgb";
    SDL_DestroySurface(rgba);SDL_DestroySurface(pixels);SDL_DestroyTexture(texture);
    check(actual==wanted,"monitor "+std::to_string(monitor)+" "+expected+" expected "+wanted+" got "+actual);
}
int main(int argc,char**) {
 try {
    const bool software=argc>1;
    int cases=0;
    for(const std::string global:{"fit","fill","stretch"}) {
      for(const std::string secondary:{"","fit","fill","stretch","invalid"}) {
        Configuration config;
        config.setProperty("SDLRenderDriver",std::string(software?"software":"opengles2"));
        config.setProperty("screenOrder",std::string(software?"0,0":"0,1"));
        config.setProperty("layoutScaleMode",global);
        if(!secondary.empty())config.setProperty("layoutScaleMode1",secondary);
        config.setProperty("vSync",false);
        for(int i=0;i<2;++i) {
          config.setProperty("horizontal"+std::to_string(i),640);
          config.setProperty("vertical"+std::to_string(i),480);
          config.setProperty("fullscreen"+std::to_string(i),false);
        }
        Logger::initialize("per-monitor-scaling.log",&config);
        check(SDL::initialize(config) && SDL::getScreenCount()==2,"initialize two logical monitors");
        renderPattern(0,global);
        renderPattern(1,secondary.empty()||secondary=="invalid"?global:secondary);
        check(SDL::deInitialize(true),"deinitialize");
        Logger::deInitialize();
        ++cases;
      }
    }
    std::cout<<cases<<" rendered scaling cases pass: independent fit/fill/stretch, inheritance, invalid fallback and reinitialization\n";
 } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
