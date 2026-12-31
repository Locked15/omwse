// Public MyGUI 3.4.3 widget adapter. The Rust library owns the mailbox.
#include <MyGUI_Button.h>
#include <MyGUI_EditBox.h>
#include <MyGUI_Gui.h>
#include <MyGUI_InputManager.h>
#include <MyGUI_LanguageManager.h>
#include <MyGUI_LayerManager.h>
#include <filesystem>
#include <memory>
#include <MyGUI_ScrollView.h>
#include <MyGUI_Window.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

extern "C" int32_t omw_active();
extern "C" void omw_release();
extern "C" uint64_t omw_request(const char*, const char*, const char*, size_t, const char* const*, const char* const*);
extern "C" int32_t omw_poll(uint64_t, int32_t*, char*, size_t);

namespace {
using namespace MyGUI;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void trace(const std::string& msg) {
    std::ofstream("OMWSE/plugin.log", std::ios::app) << msg << '\n';
}
bool sessionActive() {
#ifdef OMWSE_TEST
    if (!std::ifstream("OMWSE/trial.txt").good()) return false;
    return !std::filesystem::exists("OMWSE/dialogue.enabled") || omw_active()==1;
#else
    return omw_active()==1;
#endif
}
bool usable(Widget* w) {
    return w && w->getInheritedVisible() && w->getInheritedEnabled();
}
Widget* child(Widget* w, const std::string& name, int depth=2) {
    if (!w || depth < 0) return nullptr;
    if (w->getName().ends_with(name)) return w;
    for (size_t i=0;i<w->getChildCount();++i)
        if (auto* found=child(w->getChildAt(i),name,depth-1)) return found;
    return nullptr;
}
Window* windowFor(const std::string& marker) {
    auto roots=Gui::getInstance().getEnumerator();
    Window* result=nullptr;
    while (roots.next()) {
        auto* window=roots.current()->castType<Window>(false);
        if (!usable(window) || !child(window,marker)) continue;
        if (result) return nullptr;
        result=window;
    }
    return result;
}

// A skin may put the list inside its own client. Use a read-only hit test
// and validate the ancestor chain, never inject pointer input.
Widget* listView(Widget* list) {
    const auto name=list->getName()+"_ScrollView";
    if (auto* view=list->findWidget(name)) return view;
    const auto coord=list->getAbsoluteCoord();
    for (int dy=9;dy<coord.height;dy+=23) {
        auto* hit=LayerManager::getInstance().getWidgetFromPoint(coord.left+coord.width/2,coord.top+dy);
        Widget* view=nullptr;
        for (auto* p=hit;p;p=p->getParent()) {
            if (p->getName()==name) view=p;
            if (p==list && view) return view;
        }
    }
    return nullptr;
}
std::string classify(const std::string& label) {
    static const std::pair<const char*,const char*> tags[]={
        {"#{sTravel}","travel"}, {"#{sBarter}","barter"}, {"#{sSpells}","spells"},
        {"#{sServiceTrainingTitle}","training"}, {"#{sRepair}","repair"},
        {"#{sEnchanting}","enchanting"}, {"#{sPersuasion}","persuasion"},
        {"#{sSpellMakingMenuTitle}","spellmaking"}, {"#{sCompanionShare}","companion"}
    };
    for (const auto& tag:tags)
        if (LanguageManager::getInstance().replaceTags(tag.first).asUTF8()==label) return tag.second;
    return "topic";
}
struct Item {
    std::string kind,label;
    Button* button;
    Widget* capture;
    bool operator==(const Item&) const = default;
};
struct View {
    Window* window=nullptr;
    EditBox* field=nullptr;
    EditBox* hint=nullptr;
    std::string actor;
    std::vector<Item> items;
    bool operator==(const View&) const = default;
};
class Extension final {
    View live;
    uint64_t ticket=0;
    Clock::time_point sent, hoverSince, nextPoll, checkSession{};
    std::string kind, hover, prepared, draft;
    bool hovered=false,disabled=false;
    void clear() {
        live={};
        ticket=0;
        hover.clear();
        prepared.clear();
        draft.clear();
        hovered=false;
    }
    void deactivate() {
        disabled=true;
        clear();
        // Reacquire widgets, including hidden windows. The old list may be gone.
        auto roots=Gui::getInstance().getEnumerator();
        while (roots.next()) {
            auto* window=roots.current()->castType<Window>(false);
            auto* list=child(window,"TopicsList");
            if (!list) continue;
            if (auto* view=listView(list)) {
                for (size_t i=0;i<view->getChildCount();++i)
                    if (auto* cover=view->getChildAt(i)->findWidget("OMWSE_Draft"))
                        cover->setVisible(false);
            }
            auto* bye=child(window,"ByeButton");
            auto* parent=bye ? bye->getParent() : nullptr;
            auto* field=parent ? parent->findWidget("OMWSE_Input") : nullptr;
            if (!field) continue;
            field->setVisible(false);
            if (auto* hint=parent->findWidget("OMWSE_Hint")) hint->setVisible(false);
            auto* history=child(window,"History",3);
            auto* area=history ? history->getParent() : nullptr;
            auto* scroll=child(window,"VScroll");
            if (area && scroll) {
                area->setSize(area->getWidth(),area->getHeight()+76);
                scroll->setSize(scroll->getWidth(),scroll->getHeight()+76);
            }
        }
    }
    bool attach(View& v) {
        auto* window=v.window;
        auto* bye=child(window,"ByeButton");
        auto* history=child(window,"History",3);
        auto* scroll=child(window,"VScroll");
        if (!bye || !history || !scroll || !history->getParent()) return false;
        auto* parent=bye->getParent();
        if (!parent || parent->getWidth()<290) return false;
        auto* field=parent->findWidget("OMWSE_Input");
        if (!field) {
            window->setMinSize(IntSize(500,340));
            auto* area=history->getParent();
            if (area->getHeight()<160) return false;
            area->setSize(area->getWidth(),area->getHeight()-76);
            scroll->setSize(scroll->getWidth(),scroll->getHeight()-76);
            auto align=Align::HStretch|Align::Bottom;
            auto* hint=parent->createWidget<EditBox>("MW_TextEditClient",15,area->getTop()+area->getHeight()+1,
                area->getWidth(),43,align,"OMWSE_Hint");
            hint->setEditReadOnly(true);
            hint->setEditMultiLine(true);
            hint->setEditWordWrap(true);
            hint->setNeedMouseFocus(false);
            auto* edit=parent->createWidget<EditBox>("MW_TextEdit",15,hint->getTop()+44,area->getWidth(),26,align,"OMWSE_Input");
            edit->setMaxTextLength(480);
            edit->eventEditSelectAccept+=newDelegate(this,&Extension::submit);
            edit->eventEditTextChange+=newDelegate(this,&Extension::edited);
            field=edit;
            trace("field_attached");
        }
        v.field=field->castType<EditBox>(false);
        auto* hint=parent->findWidget("OMWSE_Hint");
        v.hint=hint ? hint->castType<EditBox>(false) : nullptr;
        return v.field && v.hint;
    }
    View snapshot() {
        View v;
        v.window=windowFor("TopicsList");
        if (!v.window) return {};
        auto* list=child(v.window,"TopicsList");
        if (!usable(list)) return {};
        auto* view=listView(list);
        if (!view || !usable(view) || !attach(v)) return {};
        v.actor=v.window->getCaption().asUTF8();
        if (v.actor.empty()) return {};
        const auto prefix=list->getName()+"_item_";
        for (size_t i=0;i<view->getChildCount();++i) {
            auto* b=view->getChildAt(i)->castType<Button>(false);
            if (!usable(b) || !b->getName().starts_with(prefix)) continue;
            std::string label=b->getCaption().asUTF8();
            if (label.empty() || b->getName()!=prefix+label) continue;
            auto* cover=b->findWidget("OMWSE_Draft");
            if (!cover) {
                cover=b->createWidget<Widget>("Default",0,0,b->getWidth(),b->getHeight(),Align::Stretch,"OMWSE_Draft");
                cover->setNeedMouseFocus(true);
                cover->eventMouseButtonClick+=newDelegate(this,&Extension::click);
                cover->eventMouseWheel+=newDelegate(this,&Extension::wheel);
            }
            auto at=live.items.size()>v.items.size() ? &live.items[v.items.size()] : nullptr;
            v.items.push_back({at && at->label==label ? at->kind : classify(label), label,b,cover});
        }
        return v;
    }
    void request(const std::string& operation,const std::string& input) {
        if (live.items.empty() || input.empty()) return;
        std::vector<const char*> kinds,labels;
        for (const auto& item:live.items) {
            kinds.push_back(item.kind.c_str());
            labels.push_back(item.label.c_str());
        }
        kind=operation;
        ticket=omw_request(kind.c_str(),live.actor.c_str(),input.c_str(),labels.size(),kinds.data(),labels.data());
        sent=Clock::now();
        nextPoll=sent+25ms;
        trace(ticket ? "sent "+kind : "request_rejected");
    }
    void edited(EditBox* field) {
        if (field==live.field) {
            draft.clear();
            ticket=0;
            prepared.clear();
        }
    }
    void submit(EditBox* field) {
        if (disabled || !live.field || field!=live.field || (ticket && kind=="ask") || snapshot()!=live) return;
        std::string query=field->getOnlyText().asUTF8();
        if (query.empty()) return;
        prepared.clear();
        draft.clear();
        request("ask",query);
        if (ticket) field->setOnlyText("");
    }
    void insert(const std::string& text) {
        std::string old=live.field->getOnlyText().asUTF8();
        if (!text.empty() && (old.empty() || old==draft)) {
            live.field->setOnlyText(text);
            draft=text;
            InputManager::getInstance().setKeyFocusWidget(live.field);
            trace("draft_inserted");
        }
    }
    void wheel(Widget* sender,int delta) {
        for (const auto& item:live.items)
            if (item.capture==sender && usable(sender)) {
                item.button->eventMouseWheel(item.button,delta);
                return;
            }
    }
    void click(Widget* sender) {
        if (disabled || (ticket && kind=="ask") || snapshot()!=live) return;
        for (const auto& item:live.items) {
            if (item.capture!=sender || !usable(sender)) continue;
            if (hover==item.label && !prepared.empty()) {
                insert(prepared);
                prepared.clear();
            } else request("click",item.label);
            return;
        }
    }
    void focus(Widget* sender) {
        std::string current;
        for (const auto& item:live.items)
            if (item.capture==sender) current=item.label;
        if (current!=hover) {
            hover=current;
            prepared.clear();
            hovered=false;
            hoverSince=Clock::now();
            if (kind=="preview") ticket=0;
        }
        if (!hover.empty() && !hovered && !ticket && Clock::now()-hoverSince>=550ms) {
            hovered=true;
            request("preview",hover);
        }
    }
    void poll() {
        if (!ticket || Clock::now()<nextPoll) return;
        nextPoll=Clock::now()+30ms;
        std::array<char,2049> text{};
        int32_t index=-1;
        auto status=omw_poll(ticket,&index,text.data(),text.size());
        if (!status && Clock::now()-sent<6s) return;
        ticket=0;
        if (status!=1) { trace("no_reply "+kind); return; }
        trace("reply "+kind);
        if (kind=="preview") {
            prepared=text.data();
            live.hint->setOnlyText(prepared);
        } else if (kind=="click") {
            insert(text.data());
        } else if (kind=="ask") {
            live.hint->setOnlyText(text.data());
            if (index<0 || size_t(index)>=live.items.size() || !sessionActive()) return;
            auto selected=live.items[index];
            if (std::count_if(live.items.begin(),live.items.end(),[&](const Item& i){
                return i.label==selected.label;})!=1 || !usable(selected.button)) return;
            trace("dispatch "+selected.kind);
            clear();
            // The original list handler performs service refusals and topic scripts.
            selected.button->eventMouseButtonClick(selected.button);
        }
    }
#ifdef OMWSE_TEST
#include "trial.inc"
#endif
    void frame(float) {
        if (disabled) return;
        try {
            if (Clock::now()>=checkSession) {
                checkSession=Clock::now()+500ms;
                if (!sessionActive()) {
                    trace("client_detached");
                    return deactivate();
                }
            }
            auto v=snapshot();
            if (v!=live) {
                clear();
                live=std::move(v);
                if (live.field) {
                    live.field->setOnlyText("");
                    live.hint->setOnlyText("");
                    trace("dialogue options="+std::to_string(live.items.size()));
                }
            }
#ifdef OMWSE_TEST
            trial();
#else
            if (live.field) focus(InputManager::getInstance().getMouseFocusWidget());
#endif
            if (live.field) poll();
        } catch (...) {
            trace("adapter_error");
            try { deactivate(); } catch (...) { disabled=true; }
        }
    }
public:
    void initialize() {
        Gui::getInstance().eventFrameStart+=newDelegate(this,&Extension::frame);
        trace("initialized");
    }
    void shutdown() {
        Gui::getInstance().eventFrameStart-=newDelegate(this,&Extension::frame);
        clear();
        trace("shutdown");
    }
};
std::unique_ptr<Extension> adapter;
}

// Called directly by Gui during its normal lifetime, never by the DLL loader.
namespace omwse {
void start() {
    if (adapter || !sessionActive()) return;
    adapter=std::make_unique<Extension>();
    adapter->initialize();
}
void stop() {
    if (adapter) {
        adapter->shutdown();
        adapter.reset();
        omw_release();
    }
}
}
