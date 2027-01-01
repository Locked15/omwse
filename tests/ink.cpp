#include "../native/ink.hpp"
#include <cassert>
#include <cmath>

using namespace omwse::ink;
struct Point { float x=0, y=0; std::uint32_t colour=0; };
constexpr Palette palette{0xffcaa560u,0xffdfc99fu,0xffdfc99fu};
constexpr std::uint32_t link=0xff5080ffu;
struct Draw {
    Page page;
    std::vector<Point> batch;
    void line(const std::u32string& value,std::uint32_t colour) {
        page.run();
        for (auto c:value) {
            page.glyph(c);
            if (!printable(c)) continue;
            for (auto v : {0,1,2,1,2,3})
                batch.push_back({float(v%2)*.01f,(v<2?.04f:.02f),colour});
        }
    }
    void render() {page.paint(batch.data(),batch.size(),palette,.5f);}
    Point get(std::size_t n) const {return batch.at(n*6);}
};
int main(){
    for (bool headings:{false,true}) for (bool italic:{false,true}) {
        Draw draw;
        draw.page.headings=headings;
        draw.page.italic=italic;
        draw.page.add(Role::player,U"Law?");
        draw.page.add(Role::heading,U"Imperiallaw");
        draw.page.add(Role::speaker,U"Неворуй.");
        draw.line(U"Law?",palette.notify);
        draw.line(U"Imperial law",palette.header);
        draw.line(U"Original",palette.normal);
        draw.line(U"topic",link);
        draw.line(U"Не ",palette.notify);
        draw.line(U"воруй.",palette.notify);
        draw.line(U"Unrelated",palette.notify);
        draw.render();
        assert(draw.get(0).colour==palette.notify);
        assert(std::abs(draw.get(0).x-(italic?.0018f:0.f))<.00001f);
        assert(draw.batch[2].x==0.f && draw.batch[2].y==.02f);
        assert(draw.get(4).colour==(headings?palette.header:0));
        assert(draw.get(15).colour==palette.normal && draw.get(15).x==0);
        assert(draw.get(23).colour==link);
        assert(draw.get(28).colour==palette.normal && draw.get(35).colour==palette.normal);
        assert(draw.get(36).colour==palette.notify && draw.get(36).x==0);
    }
    Draw ambiguous;
    ambiguous.page.italic=true;
    ambiguous.page.add(Role::player,U"Balmora");
    ambiguous.page.add(Role::heading,U"Balmora");
    ambiguous.line(U"Balmora",palette.header);
    ambiguous.render();
    assert(ambiguous.get(0).colour==palette.header && ambiguous.get(0).x==0);
    Draw repeated;
    repeated.page.italic=true;
    repeated.page.add(Role::player,U"Balmora");
    repeated.page.add(Role::heading,U"Balmora");
    repeated.page.add(Role::speaker,U"Balmora");
    repeated.line(U"Balmora",palette.notify);
    repeated.line(U"Bal",palette.header);
    repeated.line(U"mora",palette.header);
    repeated.line(U"Balmora",palette.notify);
    repeated.render();
    assert(repeated.get(0).x>0 && repeated.get(0).colour==palette.notify);
    assert(repeated.get(7).colour==0 && repeated.get(13).colour==0);
    assert(repeated.get(14).colour==palette.normal && repeated.get(14).x==0);
    Draw clip;
    clip.page.add(Role::heading,U"Travel");
    clip.line(U"Travel",palette.header);
    clip.batch.resize(18);
    clip.render();
    assert(clip.get(0).colour==palette.header);
    Draw linkOnly;
    linkOnly.page.add(Role::heading,U"Travel");
    linkOnly.line(U"Travel",link);
    linkOnly.render();
    assert(linkOnly.get(0).colour==link);
    // Two hidden titles with a link after each. Check the inverse at each
    // boundary, the empty tail, and replacement by a newly scrolled page.
    for (float scale:{.001f,.0025f,.01f}) {
        Draw d;
        d.page.add(Role::heading,U"Town");
        d.line(U"Ask",palette.notify);
        d.line(U"Town",palette.header);
        d.line(U"Link",link);
        d.line(U"Ask",palette.notify);
        d.line(U"Town",palette.header);
        d.line(U"Link",link);
        d.render();
        assert(d.page.hidden.size()==2);
        Layout layout;
        auto y=[](std::size_t n){ return n==3?89:n==7?105:n==14?155:171; };
        layout.compact(d.batch.data(),d.batch.size(),d.page.hidden,40,220,scale,y);
        assert(d.get(0).y==.04f);
        assert(std::abs(d.get(7).y-.04f-16*scale)<.00001f);
        assert(std::abs(d.get(18).y-.04f-32*scale)<.00001f);
        assert(d.get(18).colour==link);
        assert(layout.nativeY(88)==88 && layout.nativeY(89)==105);
        assert(layout.nativeY(138)==154 && layout.nativeY(139)==171);
        assert(layout.nativeY(187)==219 && layout.nativeY(188)<0);
        layout.compact(d.batch.data(),d.batch.size(),{},40,220,scale,y);
        assert(layout.nativeY(139)==139 && layout.nativeY(188)==188);
    }
}
