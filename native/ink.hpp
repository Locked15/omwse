#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <map>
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

// The BookPage reserves a complete document buffer. Crop only after styling.
// OpenMW emits LT, RT, LB, RT, LB, RB, with Y increasing upwards in NDC.
template<class Vertex>
void cropWidth(Vertex* vertices,std::size_t count,float left,float right) {
    for (std::size_t i=0;i<count;i+=6) {
        auto* v=vertices+i;
        const float x=v[0].x, width=v[1].x-x;
        if (x>=left && v[1].x<=right) continue;
        if (width<=0 || x>=right || v[1].x<=left) {
            for (int j=0;j<6;++j) v[j].x=left;
            continue;
        }
        const float u=v[0].u, du=(v[1].u-u)/width;
        for (int j=0;j<6;++j) {
            v[j].x=std::clamp(v[j].x,left,right);
            v[j].u=u+(v[j].x-x)*du;
        }
    }
}

template<class Vertex>
std::size_t cropHeight(Vertex* vertices,std::size_t count,float top,float bottom) {
    std::size_t written=0;
    for (std::size_t i=0;i<count;i+=6) {
        auto* v=vertices+i;
        const float y=v[0].y, height=y-v[2].y;
        if (!v[0].colour || v[1].x<=v[0].x || height<=0 || y<=bottom || v[2].y>=top) continue;
        if (y>top || v[2].y<bottom) {
            // Interpolate both texture coordinates and the oblique edges.
            const float t=v[0].v, dt=(v[2].v-t)/height;
            const float dx=(v[2].x-v[0].x)/height;
            for (int j=0;j<6;++j) {
                const float clipped=std::clamp(v[j].y,bottom,top);
                v[j].x+=(v[j].y-clipped)*dx;
                v[j].v=t+(y-clipped)*dt;
                v[j].y=clipped;
            }
        }
        if (i!=written) std::copy_n(v,6,vertices+written);
        written+=6;
    }
    return written;
}

// Cut coordinates are in the unmodified BookPage's screen space. Map the
// native scroll range onto the compact document, keeping both ends anchored.
struct Layout {
    struct Cut { int top, height; std::size_t startVertex; };
    std::vector<Cut> cuts;
    int bias=0, bottom=0;
    int nativeY(int visual) const {
        if (cuts.empty()) return visual;
        visual-=bias;
        for (auto cut:cuts) {
            if (visual<cut.top) break;
            visual+=cut.height;
        }
        return visual>=bottom ? -1000000 : visual;
    }
    template<class Vertex,class Baseline>
    void compact(Vertex* vertices,std::size_t count,const std::vector<Hidden>& hidden,
                 int top,int end,float pixel,Baseline lineTop,int scroll=0,int viewport=0) {
        cuts.clear();
        bottom=end;
        bias=0;
        if (!(pixel>0) || end<=top || !count || hidden.empty() || !vertices) return;
        int previous=top, removed=0;
        for (const auto& range:hidden) {
            if (range.after<=range.first || range.after>=count/6) continue;
            const int start=lineTop(range.first);
            const int stop=lineTop(range.after);
            if (start<previous || start>=stop || stop>end) continue;
            cuts.push_back({start,stop-start,range.after*6});
            previous=stop;
            removed+=stop-start;
        }
        // OpenMW uses max(height - viewport, 2) - 1 as the last position.
        const int last=std::max(1,end-top-viewport-1);
        if (scroll>0 && viewport>0)
            bias=static_cast<int>(std::lround(double(scroll)*std::min(last,removed)/last));
        std::size_t index=0;
        int offset=-bias;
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
    static constexpr std::size_t maxGlyphs=262144;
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
        struct Match { std::size_t first,after; const Entry* row; };
        std::vector<Match> matches;
        std::map<const Entry*,std::vector<std::size_t>> duplicates;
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
            if (!selected) { ++i; continue; }
            auto* start=vertices+first*6;
            auto* end=vertices+starts[limit]*6;
            if (!std::all_of(start,end,[colour](const auto& v){ return v.colour==colour; })) {
                ++i;
                continue;
            }
            if (ambiguous) duplicates[selected].push_back(matches.size());
            matches.push_back({first,starts[limit],ambiguous ? nullptr : selected});
            i=limit;
        }
        // A player can type the exact topic name, or repeat an NPC's words.
        // Resolve equal-colour collisions in delivery order only when the
        // complete document accounts for every registered occurrence.
        for (const auto& [key,indices]:duplicates) {
            const auto colour=vertices[matches[indices.front()].first*6].colour;
            std::vector<const Entry*> ordered;
            for (const auto& row:rows) {
                if (row.letters==key->letters &&
                    (row.role==Role::heading ? palette.header : palette.notify)==colour)
                    ordered.push_back(&row);
            }
            if (ordered.size()==indices.size())
                for (std::size_t j=0;j<indices.size();++j) matches[indices[j]].row=ordered[j];
        }
        for (const auto& [first,after,selected]:matches) {
            if (!selected) continue;
            auto* start=vertices+first*6;
            auto* end=vertices+after*6;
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
                hidden.push_back({first,after});
                for (auto v=start;v!=end;++v) v->colour=0;
                ++changed;
            }
        }
        return changed;
    }
};
}
