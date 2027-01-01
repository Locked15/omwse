// This adapter is compiled as part of our own MyGUI build. Only the current
// BookPage draw batch is borrowed; no renderer-owned pointers outlive it.
namespace omwse {
namespace {
struct InkState final : MyGUI::IUnlinkWidget {
    ink::Page page;
    ink::Layout layout;
    MyGUI::Widget* history=nullptr;
    int fontSize=0;
    ink::Palette colours;
    std::string scene;
    MyGUI::IntCoord document, viewport;
    bool drawing=false, visible=false;
    void _unlinkWidget(MyGUI::Widget* widget) override {
        if (history!=widget) return;
        history=nullptr;
        visible=false;
        layout.cuts.clear();
    }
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
    const bool changed=history!=style.history || scene!=style.scene ||
        headings!=style.page.headings || italic!=style.page.italic || fontSize!=style.fontSize;
    if (changed) {
        style.layout.cuts.clear();
        if (history && history->getSubWidgetText()) history->getSubWidgetText()->_updateView();
    }
    style.history=history;
    style.fontSize=fontSize;
    style.page.headings=headings;
    style.page.italic=italic;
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
    style.visible=true;
}
int historyMouseY(MyGUI::Widget* widget,int top) noexcept {
    if (!style.visible || widget!=style.history || !widget || style.page.headings ||
        style.layout.cuts.empty()) return top;
    // A resize can change wrapping even when the absolute top is unchanged.
    // Suppress stale link hits until the new page has been drawn.
    if (!widget->getParent() || style.document!=widget->getAbsoluteCoord() ||
        style.viewport!=widget->getParent()->getAbsoluteCoord()) return -1000000;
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
void inkRun() noexcept {
    if (!style.drawing) return;
    try { style.page.run(); } catch (...) { style.drawing=false; }
}
void inkGlyph(unsigned int c) noexcept {
    if (!style.drawing) return;
    try { style.page.glyph(c); } catch (...) { style.drawing=false; }
}

namespace {
// TextFormat is a private OpenMW draw item. Its only public route to the
// page is the cropped rectangle read by RenderXform during doRender().
// Borrow the mutable widget's margins for this call only, including on throw.
struct PageCapture {
    MyGUI::IntRect& margin;
    const MyGUI::IntRect saved;
    explicit PageCapture(MyGUI::Widget& history)
        : margin(const_cast<MyGUI::IntRect&>(history._getMargin())), saved(margin) {}
    ~PageCapture() {
        margin=saved;
        style.drawing=false;
    }
};

bool compose(MyGUI::Vertex* vertices,std::size_t& count,const MyGUI::RenderTargetInfo& target,
             const MyGUI::IntRect& margin) {
    auto* history=style.history;
    const auto doc=history->getAbsoluteCoord();
    const auto view=history->getParent()->getAbsoluteCoord();
    const auto x=[&](int p){return 2.f*((p-target.leftOffset)*target.pixScaleX+target.hOffset)-1.f;};
    const auto y=[&](int p){return 1.f-2.f*((p-target.topOffset)*target.pixScaleY+target.vOffset);};
    const float left=x(doc.left+margin.left), right=x(doc.right()-margin.right);
    const float top=y(doc.top+margin.top), bottom=y(doc.bottom()-margin.bottom);
    if (left>=right || top<=bottom || count!=style.page.glyphs.size()*6 ||
        style.page.glyphs.size()>ink::Page::maxGlyphs) return false;

    ink::cropWidth(vertices,count,left,right);
    const auto changed=style.page.paint(vertices,count,style.colours,target.pixScaleX/target.pixScaleY,right);
    if (!style.page.hidden.empty()) {
        auto& manager=MyGUI::FontManager::getInstance();
        auto* font=manager.getByName(manager.getDefaultFont());
        if (!font || font->getDefaultHeight()<=0) return false;
        const float scale=style.fontSize>=8 && style.fontSize<=128
            ? style.fontSize/static_cast<float>(font->getDefaultHeight()) : 1.f;
        const auto lineTop=[&](std::size_t index) {
            const auto* glyph=font->getGlyphInfo(style.page.glyphs[index]);
            if (!glyph) return -1000000;
            const float pos=((1.f-vertices[index*6].y)*.5f-target.vOffset)/target.pixScaleY+target.topOffset;
            return static_cast<int>(std::lround(pos-glyph->bearingY*scale));
        };
        style.layout.compact(vertices,count,style.page.hidden,doc.top,doc.bottom(),2.f*target.pixScaleY,
            lineTop,view.top-doc.top,view.height);
    }
    count=ink::cropHeight(vertices,count,top,bottom);
    style.document=doc;
    style.viewport=view;
#ifdef OMWSE_TEST
    static unsigned samples=0;
    if (changed && samples++<24) trace("ink_applied "+std::to_string(changed)
        +" cuts="+std::to_string(style.layout.cuts.size()));
#else
    (void)changed;
#endif
    return true;
}
}

void renderPage(MyGUI::ISubWidget* item,MyGUI::Vertex* vertices,std::size_t& count,
                const MyGUI::RenderTargetInfo& target) {
    auto* history=style.history;
    if (!style.visible || style.page.rows.empty() || !history || !history->getParent() ||
        !vertices || target.pixScaleX<=0 || target.pixScaleY<=0 ||
        item->getTypeName()!=MyGUI::ISubWidget::getClassTypeName()) {
        item->doRender();
        return;
    }
    {
        PageCapture capture(*history);
        // Probe with an empty history viewport. A different book still draws
        // normally, and its vertices and link coordinates are left untouched.
        capture.margin.top=history->getHeight();
        capture.margin.bottom=history->getHeight();
        item->doRender();
        if (count) return;
        // BookPage allocates the sum of all printable runs, not just the
        // visible ones. Include glyph bearings and overlong unbroken words.
        capture.margin=MyGUI::IntRect(-256,-256,-16777216,-256);
        style.page.begin();
        style.drawing=true;
        item->doRender();
        if (!count) return;
        const bool captured=style.drawing;
        style.drawing=false;
        style.layout.cuts.clear();
        try {
            if (captured && compose(vertices,count,target,capture.saved)) return;
        } catch (...) {}
    }
    // Never submit an unclipped buffer on failure.
    style.layout.cuts.clear();
    count=0;
    item->doRender();
}
}
