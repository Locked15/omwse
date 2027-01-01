#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace omwse::ink {
// Dialogue BookPage emits one quad per printable character. Discard whitespace
// just as its GlyphStream does, including spaces removed at a soft line break.
inline bool printable(char32_t c) {
    return c>32 && c!=0x1680 && c!=0x180e && (c<0x2000 || c>0x200b)
        && c!=0x202f && c!=0x205f && c!=0x3000 && c!=0xfeff;
}
enum class Role { player, speaker, heading };
struct Entry {
    Role role;
    std::u32string letters;
};
struct Palette {
    std::uint32_t normal=0, notify=0, header=0;
};
struct Hidden {
    std::size_t first,after;
};

// Map visible points back to the original BookPage for hit testing. Keep
// cuts in native screen pixels, independent of the renderer's NDC format.
struct Layout {
    struct Cut { int top, height; std::size_t startVertex; };
    std::vector<Cut> cuts;
    int bottom=0;
    int nativeY(int visual) const {
        if (cuts.empty()) return visual;
        for (auto cut:cuts) {
            if (visual<cut.top) break;
            visual+=cut.height;
        }
        // The vacant tail must never select off-screen hyperlinks.
        return visual>=bottom ? -1000000 : visual;
    }
    template<class Vertex,class Baseline>
    void compact(Vertex* vertices,std::size_t count,const std::vector<Hidden>& hidden,
                 int top,int end,float pixel,Baseline lineTop) {
        cuts.clear();
        bottom=end;
        if (!(pixel>0) || end<=top || !count || hidden.empty() || !vertices) return;
        int previous=top;
        for (const auto& range:hidden) {
            if (range.after<=range.first || range.after>=count/6) continue;
            const int start=lineTop(range.first);
            const int stop=lineTop(range.after);
            if (start<previous || start>=stop || stop>end) continue;
            cuts.push_back({start,stop-start,range.after*6});
            previous=stop;
        }
        std::size_t index=0;
        int offset=0;
        for (std::size_t i=0;i<count;++i) {
            if (index<cuts.size() && i==cuts[index].startVertex) {
                offset+=cuts[index].height;
                ++index;
            }
            if (offset) vertices[i].y+=pixel*static_cast<float>(offset);
        }
    }
};
struct Page {
    static constexpr std::size_t maxGlyphs=16384;
    std::vector<Entry> rows;
    std::vector<Hidden> hidden;
    std::u32string glyphs;
    std::vector<std::size_t> starts;
    bool headings=false, italic=false;

    void add(Role role, std::u32string text) {
        if (text.empty() || text.size()>4096) return;
        if (rows.size()>=256) rows.erase(rows.begin());
        rows.push_back({role,std::move(text)});
    }
    void begin() { glyphs.clear(); starts.clear(); }
    void run() {
        if (starts.empty() || starts.back()!=glyphs.size()) starts.push_back(glyphs.size());
    }
    void glyph(char32_t c) {
        if (printable(c) && glyphs.size()<=maxGlyphs) glyphs.push_back(c);
    }

    // Only alter entire, registered runs. Never guess based on line parity.
    // Unknown widgets, truncated geometry and native links stay unchanged.
    template<class Vertex>
    std::size_t paint(Vertex* vertices, std::size_t count, const Palette& palette, float aspect=1.f, float right=1.f) {
        hidden.clear();
        if (!vertices || glyphs.empty() || starts.empty() || starts.front()!=0 ||
            glyphs.size()>maxGlyphs || count!=glyphs.size()*6 || !palette.normal) return 0;
        if (starts.back()!=glyphs.size()) starts.push_back(glyphs.size());
        std::size_t changed=0;
        std::u32string_view visible=glyphs;
        for (std::size_t i=0;i+1<starts.size();) {
            const auto first=starts[i];
            const auto colour=vertices[first*6].colour;
            if (colour!=palette.notify && colour!=palette.header) { ++i; continue; }
            std::size_t limit=i+1;
            const Entry* selected=nullptr;
            bool ambiguous=false;
            for (const auto& entry:rows) {
                if (entry.letters.front()!=visible[first] ||
                    !visible.substr(first).starts_with(entry.letters)) continue;
                auto end=std::lower_bound(starts.begin()+i+1,starts.end(),first+entry.letters.size());
                if (end==starts.end() || *end!=first+entry.letters.size()) continue;
                if (entry.role==Role::heading ? colour!=palette.header : colour!=palette.notify) continue;
                if (selected && selected->letters.size()==entry.letters.size() && selected->role!=entry.role) {
                    ambiguous=true;
                    continue;
                }
                if (!selected || entry.letters.size()>selected->letters.size()) {
                    selected=&entry;
                    limit=static_cast<std::size_t>(end-starts.begin());
                    ambiguous=false;
                }
            }
            if (!selected || ambiguous) { ++i; continue; }
            auto* start=vertices+first*6;
            auto* end=vertices+starts[limit]*6;
            if (std::all_of(start,end,[colour](const auto& v){ return v.colour==colour; })) {
                if (selected->role==Role::player) {
                    if (italic && aspect>0.f && aspect<10.f) {
                        // A slight oblique around the baseline; never change
                        // advances, text metrics or link hit rectangles.
                        for (auto v=start;v!=end;v+=6) {
                            const float h=v[0].y-v[2].y;
                            const float shift=std::min(h*.18f*aspect,right-v[1].x);
                            if (shift>0.f && shift<=h*2.f) {
                                v[0].x+=shift; v[1].x+=shift; v[3].x+=shift;
                            }
                        }
                        ++changed;
                    }
                } else if (selected->role==Role::speaker) {
                    for (auto v=start;v!=end;++v) v->colour=palette.normal;
                    ++changed;
                } else if (!headings) {
                    // Only a whole matched title may collapse. The response
                    // below it and all later lines share the same transform.
                    hidden.push_back({first,starts[limit]});
                    for (auto v=start;v!=end;++v) v->colour=0;
                    ++changed;
                }
            }
            i=limit;
        }
        return changed;
    }
};
}
