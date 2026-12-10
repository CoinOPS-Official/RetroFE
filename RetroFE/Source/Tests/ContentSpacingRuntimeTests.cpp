#include "../Database/Configuration.h"
#include "../Graphics/Component/ScrollingList.h"
#include "../Graphics/Component/Text.h"
#include "../Graphics/Font.h"
#include "../Graphics/Page.h"
#include "../SDL.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
static void require(bool ok, const char* msg) { if (!ok) { std::fprintf(stderr,"FAIL %s: %s\n",msg,SDL_GetError()); std::exit(1); } }
static void near(float a,float b,const char* msg) { if (std::abs(a-b)>.05f) { std::fprintf(stderr,"FAIL %s %.3f != %.3f\n",msg,a,b); std::exit(1); } }
int main(int argc,char** argv) {
    require(argc>1,"supply font path");
    Configuration config;
    config.setProperty("screenOrder",std::string("0"));
    config.setProperty("horizontal0",1920); config.setProperty("vertical0",1080);
    config.setProperty("fullscreen0",false); config.setProperty("hideMouse",false);
    config.setProperty("vSync",false); config.setProperty("SDLRenderDriver",std::string("software"));
    config.setProperty("layoutScaleMode",std::string("stretch"));
    require(SDL::initialize(config),"SDL init"); require(TTF_Init(),"TTF init");
    {
    Page page(config,1920,1080);
    FontManager font(argv[1],32,{255,255,255,255},false,0,0);
    require(font.initialize(),"font init");
    Text label("ALL",page,&font,0);
    ViewInfo style; style.FontSize=30;style.LetterSpacing=2.2f;
    float w=0,h=0,w2=0,h2=0;
    require(label.getContentDimensions(style,w,h),"measure ALL");
    require(label.getContentDimensions(style,w2,h2),"cached ALL"); near(w,w2,"cache width");
    label.setText("FAVORITES");require(label.getContentDimensions(style,w2,h2)&&w2>w,"title invalidates size");
    style.LetterSpacing=5; float spaced=0;require(label.getContentDimensions(style,spaced,h2)&&spaced>w2,"tracking invalidates size");
    style.FontSize=20;require(label.getContentDimensions(style,w2,h2)&&w2<spaced,"font size invalidates size");
    Component image(page);image.baseViewInfo.ImageWidth=400; image.baseViewInfo.ImageHeight=200;
    ViewInfo imageStyle;imageStyle.Height=100;
    require(image.getContentDimensions(imageStyle,w,h),"image aspect");near(w,200,"scaled image width");near(h,100,"scaled image height");
    for (bool horizontal : {true,false}) for(bool enabled : {false,true}) {
        ScrollingList list(config,page,false,false,true,false,&font,"","null","null",false);
        list.horizontalScroll=horizontal;list.enableTextOnly(true);list.setTextFormat("uppercase");
        if(enabled)list.setContentSpacing(40);
        list.setSelectedIndex(2);
        auto* points=new std::vector<ViewInfo*>;
        auto events=std::make_shared<std::vector<std::shared_ptr<AnimationEvents>>>();
        for(int i=0;i<5;++i) {
            auto* v=new ViewInfo;v->X=960;v->Y=540;v->XOrigin=.5f;v->YOrigin=.5f;
            v->FontSize=30;v->LetterSpacing=2.2f;
            if(horizontal)v->XOffset=(i-2)*160;else v->YOffset=(i-2)*60;
            points->push_back(v);events->push_back(std::make_shared<AnimationEvents>());
        }
        list.setPoints(points,events);
        std::vector<Item> storage(7);std::vector<Item*> items;
        const char* names[]={"all","favorites","beat em' ups","fighting","puzzler","themes","last played"};
        for(int i=0;i<7;++i){storage[i].title=names[i];storage[i].name=names[i];items.push_back(&storage[i]);}
        list.setItems(&items);list.allocateSpritePoints();
        auto check=[&] {
            // getComponents returns raw ring storage; sort by position to inspect neighbours.
            std::vector<Component*> cs=list.getComponents();
            std::sort(cs.begin(),cs.end(),[&](Component* a,Component* b){return horizontal?a->baseViewInfo.X+a->baseViewInfo.XOffset < b->baseViewInfo.X+b->baseViewInfo.XOffset:a->baseViewInfo.Y+a->baseViewInfo.YOffset < b->baseViewInfo.Y+b->baseViewInfo.YOffset;});
            float previousEdge=0;
            for(size_t i=0;i<cs.size();++i){
                auto* c=cs[i];float cw=0,ch=0;require(c->getContentDimensions(c->baseViewInfo,cw,ch),"component dimensions");
                float extent=horizontal?cw:ch;
                float pos=horizontal?c->baseViewInfo.X+c->baseViewInfo.XOffset:c->baseViewInfo.Y+c->baseViewInfo.YOffset;
                if(i){if(enabled)near(pos-extent/2-previousEdge,40,"equal edge gap");else near(pos-(horizontal?cs[i-1]->baseViewInfo.X+cs[i-1]->baseViewInfo.XOffset:cs[i-1]->baseViewInfo.Y+cs[i-1]->baseViewInfo.YOffset),horizontal?160:60,"explicit spacing unchanged");}
                previousEdge=pos+extent/2;
            }
            near(horizontal?cs[2]->baseViewInfo.X+cs[2]->baseViewInfo.XOffset:cs[2]->baseViewInfo.Y+cs[2]->baseViewInfo.YOffset,horizontal?960:540,"selected anchor");
        };
        check();
        for(int k=0;k<16;++k){list.scroll(k<8);for(int frame=0;frame<12;++frame)list.update(.05f);check();}
        list.scrollToSelectedIndex(list.nextSelectedIndex(true),true,.2f);for(int frame=0;frame<8;++frame)list.update(.05f);check();
        list.setItems(&items);list.reallocateSpritePoints(Page::VideoPoolPolicy::Preserve);check();
    }
    }
    std::puts("PASS: real font measurement, invalidation, image sizing, horizontal/vertical gaps, both scroll directions, wrapping, explicit compatibility and reallocation");
}
