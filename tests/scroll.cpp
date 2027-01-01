// Exercise the actual adapter with a BookPage-like emitter and no game process.
#include "../native/ink.hpp"
#include <cassert>
#include <stdexcept>

namespace MyGUI {
struct IntCoord {
    int left=0,top=0,width=0,height=0;
    int right() const { return left+width; }
    int bottom() const { return top+height; }
    bool operator==(const IntCoord&) const = default;
};
struct IntRect {
    int left=0,top=0,right=0,bottom=0;
    bool operator==(const IntRect&) const = default;
};
struct RenderTargetInfo {
    float pixScaleX=.001f,pixScaleY=.002f,hOffset=.01f,vOffset=.005f;
    int leftOffset=3,topOffset=7;
};
struct Vertex { float x,y,u,v; unsigned colour; };
struct ISubWidget {
    static int getClassTypeName() { return 1; }
    int getTypeName() const { return 1; }
    void _updateView() {}
    virtual void doRender()=0;
};
struct Widget {
    Widget* parent=nullptr;
    IntCoord coord{};
    IntRect margin{};
    Widget* getParent() { return parent; }
    ISubWidget* getSubWidgetText() { return nullptr; }
    bool getInheritedVisible() { return true; }
    IntCoord getAbsoluteCoord() { return coord; }
    const IntRect& _getMargin() { return margin; }
    int getHeight() { return coord.height; }
};
struct IUnlinkWidget { virtual void _unlinkWidget(Widget*)=0; };
struct UString {
    std::string text;
    explicit UString(std::string t):text(std::move(t)){}
    std::string asUTF8() const { return text; }
    struct Iterator {
        const char* p;
        bool operator==(const Iterator&) const = default;
        char getCharacter() const { return *p; }
        void moveNext() { ++p; }
    };
    Iterator begin() const { return {text.data()}; }
    Iterator end() const { return {text.data()+text.size()}; }
};
struct Manager {
    static Manager& getInstance() { static Manager m; return m; }
    UString replaceTags(const std::string&) { return UString(""); }
    int getVertexFormat() { return 0; }
    int getDefaultFont() { return 0; }
    Manager* getByName(int) { return this; }
    int getDefaultHeight() { return 16; }
    int bearingY=2;
    Manager* getGlyphInfo(char32_t) { return this; }
};
using LanguageManager=Manager;
using RenderManager=Manager;
using FontManager=Manager;
struct Colour { static int parse(std::string) { return 0; } };
enum class VertexColourType {ColourARGB};
namespace texture_utility {
unsigned toNativeColour(int,VertexColourType) {return 0;}
void convertColour(unsigned&,int) {}
}
}

#include "../native/ink.inc"
using namespace MyGUI;
using namespace omwse;
constexpr unsigned notify=0xffdddddd, normal=0xff998800, link=0xff0000ff;
struct Book final : ISubWidget {
    Widget view,history{&view};
    RenderTargetInfo target;
    Vertex buffer[6*64]{};
    std::size_t count=0;
    bool foreign=false,broken=false,fail=false;
    int wrap=0,answer=0,linkTop=0;
    void resize(int width,int height,int scroll) {
        wrap=width<100 ? 2 : 1;
        answer=41+16*wrap;
        linkTop=answer+16*(wrap+1)+9;
        const int length=linkTop+16;
        view.coord={30,50,width,height};
        history.coord={30,50-scroll,width,std::max(length,height)};
        history.margin={0,scroll,0,history.coord.height-scroll-height};
    }
    float y(int pos) const {
        return 1-2*((pos-target.topOffset)*target.pixScaleY+target.vOffset);
    }
    void line(int top,const char* text,unsigned colour) {
        const auto m=history.margin;
        if (!foreign && (top+16<=m.top || top>=history.getHeight()-m.bottom)) return;
        inkRun();
        int x=30;
        for (;*text;++text,x+=8) {
            inkGlyph(*text);
            if (broken && top==0) continue;
            for (int i:{0,1,2,1,2,3}) {
                float u=i%2,v=i/2;
                float px=2*((x+u*8-target.leftOffset)*target.pixScaleX+target.hOffset)-1;
                buffer[count++]={px,y(history.coord.top+top+2+int(v)*12),u,v,colour};
            }
        }
    }
    void doRender() override {
        count=0;
        if (fail && history.margin.top<0) throw std::runtime_error("draw failed");
        line(0,"Hi",notify);
        if (wrap==1) line(25,"TownHall",notify);
        else { line(25,"Town",notify); line(41,"Hall",notify); }
        line(answer-16,"Lore",normal);
        line(answer,"One",notify);
        if (wrap==1) line(answer+16,"TwoThree",notify);
        else { line(answer+16,"Two",notify); line(answer+32,"Three",notify); }
        line(linkTop,"Link",link);
    }
    void draw() {
        const auto saved=history.margin;
        renderPage(this,buffer,count,target);
        assert(history.margin==saved);
    }
};
int main() {
    Vertex quad[]={{0,1,0,0,link},{4,1,1,0,link},{0,-1,0,1,link},
                   {4,1,1,0,link},{0,-1,0,1,link},{4,-1,1,1,link}};
    ink::cropWidth(quad,6,1,3);
    assert(quad[0].u==.25f && quad[5].u==.75f);
    assert(ink::cropHeight(quad,6,.5f,-.5f)==6);
    assert(quad[1].v==.25f && quad[4].v==.75f);
    ink::cropWidth(quad,6,4,8);
    assert(!ink::cropHeight(quad,6,1,-1));

    Book b;
    b.resize(144,51,0);
    pageStyle("first",false,true,&b.history,16);
    style.colours={normal,notify,notify};
    rememberRow(ink::Role::player,"Hi");
    rememberRow(ink::Role::heading,"Town Hall");
    rememberRow(ink::Role::speaker,"One Two Three");
    for (int width:{144,80,150}) for (int height:{51,37,96,180}) {
        b.resize(width,height,0);
        const int last=std::max(0,b.linkTop+16-height-1);
        for (int pos=0;pos<=last*2;++pos) {
            int scroll=std::min(pos,2*last-pos);
            b.resize(width,height,scroll);
            b.draw();
            const int removed=b.wrap*16;
            int offset=scroll-(last?int(std::lround(double(scroll)*std::min(last,removed)/last)):0);
            assert(style.layout.cuts.size()==1 && style.layout.cuts[0].height==removed);
            const int visualLink=50+b.linkTop-removed-offset;
            assert(historyMouseY(&b.history,visualLink)==50+b.linkTop-scroll);
            int blue=0,gold=0;
            for (std::size_t i=0;i<b.count;i+=6) {
                auto* quad=b.buffer+i;
                assert(quad[0].y<=b.y(50)+.00001f && quad[2].y>=b.y(50+height)-.00001f);
                assert(quad[0].v>=0 && quad[2].v<=1.00001f);
                if (quad[0].colour==notify) {
                    assert(offset<15 && quad[0].x>quad[2].x);
                } else if (quad[0].colour==link) ++blue;
                else { assert(quad[0].colour==normal); ++gold; }
            }
            if (visualLink+3<50+height && visualLink+13>50) assert(blue==4);
            if (offset+height>28 && offset<b.linkTop-removed-12) assert(gold>0);
        }
        b.view.coord.width+=1;
        assert(historyMouseY(&b.history,60)<0);
    }
    b.resize(144,180,0);
    pageStyle("first",true,false,&b.history,16);
    b.draw();
    assert(style.layout.cuts.empty() && b.buffer[12].colour==notify);
    assert(b.buffer[14*6].colour==normal);
    b.foreign=true;
    b.draw();
    assert(b.buffer[14*6].colour==notify);
    b.foreign=false;
    b.resize(80,32,41);
    b.broken=true;
    b.draw();
    assert(style.layout.cuts.empty() && b.count==8*6);
    b.fail=true;
    const auto saved=b.history.margin;
    try { b.draw(); assert(false); } catch (const std::runtime_error&) {}
    assert(saved==b.history.margin && !style.drawing);
    style._unlinkWidget(&b.history);
    assert(!style.history && !style.visible);
    pageStyle("next",false,false,&b.history,16);
    assert(style.page.rows.empty());
}
