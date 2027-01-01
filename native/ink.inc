// This adapter is compiled as part of our own MyGUI build. Only the current
// BookPage draw batch is borrowed; no renderer-owned pointers outlive it.
namespace omwse {
namespace {
struct InkState {
    ink::Page page;
    ink::Layout layout;
    MyGUI::Widget* history=nullptr;
    int historyTop=0, fontSize=0;
    ink::Palette colours;
    std::string scene;
    MyGUI::IntCoord clip;
    bool drawing=false, visible=false;
};
thread_local InkState style;

std::uint32_t themeColour(const std::string& key) {
    const auto tag=MyGUI::LanguageManager::getInstance().replaceTags("#{fontcolour="+key+"}").asUTF8();
    if (tag.empty() || tag.front()=='#') return 0;
    auto packed=MyGUI::texture_utility::toNativeColour(MyGUI::Colour::parse(tag),
        MyGUI::VertexColourType::ColourARGB) | 0xff000000u;
    MyGUI::texture_utility::convertColour(packed,MyGUI::RenderManager::getInstance().getVertexFormat());
    return packed;
}
}
void pageStyle(const std::string& scene, bool headings, bool italic, MyGUI::Widget* history, int fontSize=0) {
    auto* viewport=history ? history->getParent() : nullptr;
    if (history!=style.history || scene!=style.scene || headings!=style.page.headings ||
        !history || history->getAbsoluteTop()!=style.historyTop) style.layout.cuts.clear();
    style.history=history;
    style.historyTop=history ? history->getAbsoluteTop() : 0;
    style.fontSize=fontSize;
    style.visible=false;
    if (scene!=style.scene) {
        style.page.rows.clear();
        style.scene=scene;
        style.colours={};
    }
    if (scene.empty() || !viewport || !viewport->getInheritedVisible()) return;
    if (!style.colours.normal) {
        style.colours={themeColour("normal"),themeColour("notify"),themeColour("header")};
    }
    style.page.headings=headings;
    style.page.italic=italic;
    style.clip=viewport->getAbsoluteCoord();
    style.visible=true;
}
int historyMouseY(MyGUI::Widget* widget,int top) noexcept {
    if (!style.visible || widget!=style.history || !widget || style.page.headings ||
        style.historyTop!=widget->getAbsoluteTop()) return top;
    return style.layout.nativeY(top);
}
void rememberRow(ink::Role role, const std::string& text) {
    if (!style.visible) return;
    const MyGUI::UString value(text);
    std::u32string key;
    for (auto it=value.begin();it!=value.end();it.moveNext()) {
        auto c=static_cast<char32_t>(it.getCharacter());
        if (c!=U'#' && ink::printable(c)) key.push_back(c);
    }
    style.page.add(role,std::move(key));
}
void inkBegin(MyGUI::ISubWidget* item) noexcept {
    style.drawing=style.visible && !style.page.rows.empty() && item &&
        item->getTypeName()==MyGUI::ISubWidget::getClassTypeName();
    if (style.drawing) style.page.begin();
}
void inkRun() noexcept {
    if (!style.drawing) return;
    try { style.page.run(); } catch (...) { style.drawing=false; }
}
void inkGlyph(unsigned int c) noexcept {
    if (!style.drawing) return;
    try { style.page.glyph(c); } catch (...) { style.drawing=false; }
}
void inkEnd(MyGUI::Vertex* vertices,std::size_t count,const MyGUI::RenderTargetInfo& target) noexcept {
    if (!style.drawing) return;
    style.drawing=false;
    if (!vertices || !count || count>ink::Page::maxGlyphs*6 || target.pixScaleX<=0 || target.pixScaleY<=0) return;
    const auto& rect=style.clip;
    for (std::size_t i=0;i<count;++i) {
        const auto& point=vertices[i];
        const float x=((1.f+point.x)*.5f-target.hOffset)/target.pixScaleX+target.leftOffset;
        const float y=((1.f-point.y)*.5f-target.vOffset)/target.pixScaleY+target.topOffset;
        if (!(x>=rect.left-1 && x<=rect.right()+1 && y>=rect.top-1 && y<=rect.bottom()+1)) return;
    }
    const float right=2.f*((rect.right()-target.leftOffset)*target.pixScaleX+target.hOffset)-1.f;
    try {
        style.layout.cuts.clear();
        const auto changed=style.page.paint(vertices,count,style.colours,target.pixScaleX/target.pixScaleY,right);
        if (!style.page.hidden.empty()) {
            auto& manager=MyGUI::FontManager::getInstance();
            auto* font=manager.getByName(manager.getDefaultFont());
            if (font && font->getDefaultHeight()>0) {
                const float scale=style.fontSize>=8 && style.fontSize<=128
                    ? style.fontSize/static_cast<float>(font->getDefaultHeight()) : 1.f;
                const auto top=[&](std::size_t index) {
                    const auto* glyph=font->getGlyphInfo(style.page.glyphs[index]);
                    if (!glyph) return -1000000;
                    const float y=((1.f-vertices[index*6].y)*.5f-target.vOffset)/target.pixScaleY+target.topOffset;
                    return static_cast<int>(std::lround(y-glyph->bearingY*scale));
                };
                style.layout.compact(vertices,count,style.page.hidden,rect.top,rect.bottom(),2.f*target.pixScaleY,top);
            }
        }
#ifdef OMWSE_TEST
        static unsigned samples=0;
        if (changed && samples++<24) trace("ink_applied "+std::to_string(changed)
            +" cuts="+std::to_string(style.layout.cuts.size()));
#else
        (void)changed;
#endif
    } catch (...) {}
}
}
