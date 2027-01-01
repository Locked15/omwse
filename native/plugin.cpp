// Public MyGUI 3.4.3 widget adapter. The Rust library owns the mailbox.
#include <MyGUI_Button.h>
#include "field.hpp"
#ifdef OMWSE_TEST
#include <MyGUI_ListBox.h>
#include <MyGUI_TabControl.h>
#include <MyGUI_TabItem.h>
#endif
#include <MyGUI_EditBox.h>
#include <MyGUI_Gui.h>
#include <MyGUI_InputManager.h>
#include <MyGUI_LanguageManager.h>
#include <MyGUI_LayerManager.h>
#include <filesystem>
#include <memory>
#include <MyGUI_ScrollView.h>
#include <MyGUI_Window.h>
#include <MyGUI_WidgetManager.h>
#include <MyGUI_RenderManager.h>
#include <MyGUI_ISubWidget.h>
#include <MyGUI_FontManager.h>
#include <MyGUI_IFont.h>
#include <MyGUI_TextureUtility.h>
#include <MyGUI_VertexData.h>
#include "ink.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#if defined(OMWSE_TEST) && defined(_WIN32)
#include <share.h>
#include <cstdio>
#endif
#include <string>
#include <vector>

extern "C" int32_t omw_active();
extern "C" int32_t omw_options(const char*, size_t);
extern "C" void omw_release();
extern "C" void omw_presented(uint64_t);
extern "C" void omw_cancel(uint64_t);
extern "C" uint64_t omw_rewrite(const char*, const char*, const char*);
extern "C" uint64_t omw_request(const char*, const char*, const char*, size_t, const char* const*, const char* const*);
extern "C" int32_t omw_poll_v2(uint64_t, int32_t*, char*, size_t, char*, size_t);

#ifdef OMWSE_TEST
namespace { void trace(const std::string&); }
#endif
#include "ink.inc"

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
EditBox* receiver(const std::string& name="OMWSE_Dialogue_Result_v1") {
    auto roots=Gui::getInstance().getEnumerator();
    EditBox* result=nullptr;
    while (roots.next()) {
        auto* w=roots.current();
        if (w->getName()!=name) continue;
        // LuaTextEdit also has WidgetExtension's content container. Its
        // private editor can change order when the layout is updated.
        if (result || w->getTypeName()!="LuaTextEdit" || w->getVisible()) return nullptr;
        for (size_t i=0;i<w->getChildCount();++i) {
            if (auto* editor=w->getChildAt(i)->castType<EditBox>(false)) {
                if (result) return nullptr;
                result=editor;
            }
        }
        if (!result) return nullptr;
    }
    return result;
}
// The optional player script identifies a single active dialogue. Only a
// changed line following a native topic dispatch is eligible for rewriting.
struct Line {
    std::string scene, serial, hex;
};
Line lineContext() {
    const std::string prefix="OMWSE_Dialogue_Context_v1_";
    auto roots=Gui::getInstance().getEnumerator();
    Line result;
    while (roots.next()) {
        auto* w=roots.current();
        const auto& name=w->getName();
        if (!name.starts_with(prefix)) continue;
        if (w->getVisible() || !result.scene.empty() || name.size()>prefix.size()+4140) return {};
        const auto a=name.find('_',prefix.size());
        if (a==std::string::npos) return {};
        const auto b=name.find('_',a+1);
        if (b==std::string::npos) return {};
        result={name.substr(prefix.size(),a-prefix.size()),name.substr(a+1,b-a-1),name.substr(b+1)};
        for (const auto* n:{&result.scene,&result.serial})
            if (n->empty() || n->size()>20 || n->find_first_not_of("0123456789")!=std::string::npos)
                return {};
    }
    return result;
}
// An opt-in listener can checkpoint a displayed exchange immediately,
// including the last turn before Goodbye. Never send drafts or topic clicks.
std::string encodeLine(const std::string& value) {
    constexpr char digits[]="0123456789abcdef";
    std::string out;
    out.reserve(2*value.size());
    for (unsigned char c:value) {
        out.push_back(digits[c>>4]);
        out.push_back(digits[c&15]);
    }
    return out;
}
struct View {
    EditBox* endpoint=nullptr;
    Window* window=nullptr;
    EditBox* field=nullptr;
    std::string actor;
    std::vector<Item> items;
    bool sameConversation(const View& other) const {
        return field && field==other.field && window==other.window && actor==other.actor;
    }
    bool operator==(const View&) const = default;
};
class Extension final {
    View live;
#include "field.inc"
#include "editor.inc"
#include "transcript.inc"
    Line expected;
    EditBox* expectedEndpoint=nullptr;
    Clock::time_point lineDeadline{};
    void readLine() {
        if (expected.scene.empty()) return;
        auto line=lineContext();
        if (!live.field || !live.endpoint || live.endpoint!=expectedEndpoint || !enabled
            || ticket || !queuedKind.empty()
            || Clock::now()>lineDeadline || line.scene!=expected.scene) {
            expected={};
            return;
        }
        if (line.serial==expected.serial || Clock::now()<firstInput) return;
        expected={};
        if (line.hex.empty() || snapshot()!=live) return;
        kind="rewrite";
        rewriting=line;
        ticket=omw_rewrite(live.actor.c_str(),sourceQuestion.c_str(),line.hex.c_str());
        sent=Clock::now();
        nextPoll=sent+25ms;
        if (ticket) trace("sent rewrite");
    }
    uint64_t ticket=0;
    void cancelTicket() {
        if (ticket) omw_cancel(ticket);
        ticket=0;
    }
    Clock::time_point sent, hoverSince, nextPoll, checkSession{};
    std::string kind, hover, prepared, draft, submitted, submittedScene;
    bool answerVisible=false;
    static constexpr int chatHeight=34;
    bool previewDraft=false;
    bool hovered=false,disabled=false;
    void clear(bool keepTopic=false) {
        resetField();
        waiting={};
        rewriting={};
        if (!keepTopic) {
            expected={};
            sourceTicket=0;
            sourceQuestion.clear();
        }
        lastAnswer.clear();
        previewDraft=false;
        if (live.field) offer={};
        live={};
        submitted.clear();
        submittedScene.clear();
        cancelQueued();
        answerVisible=false;
        cancelTicket();
        hover.clear();
        prepared.clear();
        draft.clear();
        hovered=false;
    }
    bool enabled=true,previewEnabled=true,draftsEnabled=true;
    std::string settings;
    Clock::time_point nextSettings{}, firstInput{};
    std::string queuedKind,queuedText;
    void cancelQueued() {
        queuedKind.clear();
        queuedText.clear();
    }
    void deactivate(bool permanent=true) {
        omwse::pageStyle("",false,false,nullptr);
        expected={};
        disabled=permanent;
        editorReset();
        offer={};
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
            if (!field || !field->getVisible()) continue;
            field->setVisible(false);
            auto* history=child(window,"History",3);
            auto* area=history ? history->getParent() : nullptr;
            auto* scroll=child(window,"VScroll");
            if (area && scroll) {
                area->setSize(area->getWidth(),area->getHeight()+chatHeight);
                scroll->setSize(scroll->getWidth(),scroll->getHeight()+chatHeight);
            }
        }
    }
    void readSettings() {
        // MENU creates a hidden root with a versioned name. It carries no authority
        // to open files, choose a server address or invoke game operations.
        const std::string prefix="OMWSE_Dialogue_v1_";
        auto roots=Gui::getInstance().getEnumerator();
        std::string value;
        while (roots.next()) {
            const auto& name=roots.current()->getName();
            if (!name.starts_with(prefix)) continue;
            if (!value.empty() || name.size()>prefix.size()+32004) return;
            value=name.substr(prefix.size());
        }
        if (value.empty() || value==settings) return;
        if (value.size()<=4 || value[3]!='_' || value.substr(0,3).find_first_not_of("01")!=std::string::npos
            || !omw_options(value.data()+4,value.size()-4)) return;
        if (enabled && value[0]=='0') deactivate(false);
        enabled=value[0]=='1';
        previewEnabled=value[1]=='1';
        draftsEnabled=value[2]=='1';
        resetField();
        settings=value;
        cancelTicket();
        hover.clear();
        prepared.clear();
        hovered=false;
        trace("options applied "+value.substr(0,3));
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
            area->setSize(area->getWidth(),area->getHeight()-chatHeight);
            scroll->setSize(scroll->getWidth(),scroll->getHeight()-chatHeight);
            auto align=Align::HStretch|Align::Bottom;
            auto* edit=parent->createWidget<EditBox>("MW_TextEdit",15,area->getTop()+area->getHeight()+5,
                area->getWidth(),26,align,"OMWSE_Input");
            edit->setMaxTextLength(480);
            edit->eventEditSelectAccept+=newDelegate(this,&Extension::submit);
            edit->eventEditTextChange+=newDelegate(this,&Extension::edited);
            field=edit;
            trace("field_attached");
        }
        if (!field->getVisible()) {
            auto* area=history->getParent();
            area->setSize(area->getWidth(),area->getHeight()-chatHeight);
            scroll->setSize(scroll->getWidth(),scroll->getHeight()-chatHeight);
            field->setVisible(true);
        }
        v.field=field->castType<EditBox>(false);
        return v.field!=nullptr;
    }
    View snapshot() {
        View v;
        v.window=windowFor("TopicsList");
        if (!v.window) return {};
        auto* list=child(v.window,"TopicsList");
        if (!usable(list)) return {};
        auto* view=listView(list);
        if (!view || !usable(view) || !attach(v)) return {};
        v.endpoint=receiver();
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
            if (!cover->getVisible()) cover->setVisible(true);
            auto at=live.items.size()>v.items.size() ? &live.items[v.items.size()] : nullptr;
            v.items.push_back({at && at->label==label ? at->kind : classify(label), label,b,cover});
        }
        return v;
    }
    void request(const std::string& operation,const std::string& input) {
        if (live.items.empty() || input.empty() || waiting.id) return;
        expected={};
        // The player script reports the current participant on the next MENU
        // update. Capture fast input, but start no job on a previous profile.
        if (Clock::now()<firstInput) {
            queuedKind=operation;
            queuedText=input;
            return;
        }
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
    void restoreQuestion() {
        if (!submitted.empty() && live.field && live.field->getOnlyText().empty()) {
            live.field->setOnlyText(submitted);
            trace("question_restored");
        }
        submitted.clear();
        submittedScene.clear();
    }
    void edited(EditBox* field) {
        if (field==live.field) {
            offer={};
            draft.clear();
            previewDraft=false;
            cancelQueued();
            if (kind=="preview" || kind=="click") cancelTicket();
            hovered=true;
            prepared.clear();
        }
    }
    void submit(EditBox* field) {
        if (disabled || !enabled || waiting.id || !live.field || field!=live.field || (ticket && kind=="ask") || snapshot()!=live) return;
        std::string query=field->getOnlyText().asUTF8();
        if (query.empty()) return;
        prepared.clear();
        draft.clear();
        previewDraft=false;
        request("ask",query);
        if (ticket) {
            answerVisible=false;
            submitted=query;
            submittedScene=lineContext().scene;
            if (live.endpoint && !submittedScene.empty() && !present(ticket,"q",query)) {
                cancelTicket();
                submitted.clear();
                submittedScene.clear();
                trace("history_unavailable");
                return;
            }
            field->setOnlyText("");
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
        offer={};
        if (disabled || !enabled || waiting.id || !draftsEnabled || queuedKind=="ask" || (ticket && kind=="ask") || snapshot()!=live) return;
        for (const auto& item:live.items) {
            if (item.capture!=sender || !usable(sender)) continue;
            if (ticket && kind=="rewrite") return;
            if (hover==item.label && !prepared.empty()) {
                insert(prepared);
                prepared.clear();
            } else request("click",item.label);
            return;
        }
    }
    void focus(Widget* sender) {
        if (!previewEnabled || !draftsEnabled || !live.field || waiting.id || !expected.scene.empty()) return;
        std::string current;
        for (const auto& item:live.items)
            if (item.capture==sender) current=item.label;
        if (current!=hover) {
            hover=current;
            prepared.clear();
            hovered=false;
            hoverSince=Clock::now();
            if (kind=="preview") cancelTicket();
        }
        if (!hover.empty() && !hovered && !ticket && Clock::now()-hoverSince>=550ms) {
            if (!previewDraft && !live.field->getOnlyText().empty()) return;
            hovered=true;
            request("preview",hover);
        }
    }
    void poll() {
        if (!ticket || Clock::now()<nextPoll) return;
        nextPoll=Clock::now()+30ms;
        std::array<char,2049> text{};
        int32_t index=-1;
        std::array<char,161> message{};
        const auto polled=ticket;
        auto status=omw_poll_v2(ticket,&index,text.data(),text.size(),message.data(),message.size());
        if (!status && Clock::now()-sent<6s) return;
        cancelTicket();
        if (status!=1) {
            trace("no_reply "+kind);
            if (kind=="ask") restoreQuestion();
            return;
        }
        trace("reply "+kind);
        if (kind=="preview") {
            prepared=text.data();
            insert(prepared,true);
        } else if (kind=="click") {
            insert(text.data());
        } else if (kind=="rewrite") {
            if (index==-1 && text[0] && !message[0])
                present(polled,"r",text.data());
        } else if (kind=="ask") {
            if (index<0) {
                if (!text[0]) { restoreQuestion(); return; }
                if (message[0]) {
                    if (!live.endpoint || !sessionActive() || snapshot()!=live) {
                        trace("result_rejected");
                        restoreQuestion();
                        return;
                    }
                    auto* endpoint=live.endpoint;
                    endpoint->setOnlyText(message.data());
                    endpoint->eventEditTextChange(endpoint);
                    trace("result_sent");
                    if (snapshot()!=live) return;
                }
                if (!present(polled,"a",text.data())) {
                    trace("history_unavailable");
                    if (!message[0]) restoreQuestion();
                    return;
                }
                submitted.clear();
                submittedScene.clear();
                return;
            }
            if (size_t(index)>=live.items.size() || !sessionActive()) { restoreQuestion(); return; }
            auto selected=live.items[index];
            if (std::count_if(live.items.begin(),live.items.end(),[&](const Item& i){
                return i.label==selected.label;})!=1 || !usable(selected.button)) { restoreQuestion(); return; }
            if (selected.kind=="topic") omwse::rememberRow(omwse::ink::Role::heading,selected.label);
            trace("dispatch "+selected.kind);
#ifdef OMWSE_TEST
            if ((stage==61 || stage==83 || stage==85) && selected.kind=="topic") topicDispatched=true;
#endif
            auto question=std::move(submitted);
            clear();
            if (selected.kind=="topic") {
                sourceQuestion=std::move(question);
                sourceTicket=polled;
                expected=lineContext();
                expectedEndpoint=receiver();
                lineDeadline=Clock::now()+1500ms;
            }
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
            if (Clock::now()>=nextSettings) {
                nextSettings=Clock::now()+150ms;
                const bool pending=!submitted.empty();
                readSettings();
                if (pending && !ticket && enabled && live.field && snapshot().sameConversation(live))
                    restoreQuestion();
            }
            if (!enabled) return;
            auto v=snapshot();
            auto* window=v.window ? v.window : windowFor("TopicsList");
            auto* history=child(window,"History",3);
            auto scene=history ? lineContext().scene : std::string{};
            auto styleId=marker("OMWSE_Style_v1_",64);
            const auto prefix="OMWSE_Style_v1_"+scene+"_";
            bool styled=styleId.starts_with(prefix) && styleId.size()==prefix.size()+2
                && styleId.find_first_not_of("01",prefix.size())==std::string::npos;
            auto* bye=window ? child(window,"ByeButton") : nullptr;
            auto* label=bye ? bye->castType<MyGUI::TextBox>(false) : nullptr;
            omwse::pageStyle(styled ? scene : std::string{},styled && styleId[prefix.size()]=='1',
                styled && styleId.back()=='1',history,label ? label->getFontHeight() : 0);
            // The first player widget arrives one frame after the dialogue.
            // A queued keystroke has not created a transaction yet. Keep it
            // only when the endpoint is the sole addition to this exact view.
            if (!ticket && !live.endpoint && v.endpoint && v.sameConversation(live)
                && v.items==live.items)
                live.endpoint=v.endpoint;
            if (v!=live) {
                const bool refresh=v.sameConversation(live);
                // Selecting a native topic rebuilds the list. Retain its
                // source only across that rebuild, within this exact scene.
                if (!refresh) clear(!live.field && v.field && v.endpoint && v.endpoint==expectedEndpoint
                    && !expected.scene.empty() && lineContext().scene==expected.scene);
                live=std::move(v);
                if (live.field) {
                    if (refresh) {
                        cancelQueued();
                        // A redraw invalidates the action ticket, never the player's text.
                        // Do not retry a command against the new list automatically.
                        cancelTicket();
                        restoreQuestion();
                        hover.clear();
                        prepared.clear();
                        hovered=false;
                    } else {
                        firstInput=Clock::now()+220ms;
                        live.field->setOnlyText("");
                    }
                    trace("dialogue options="+std::to_string(live.items.size()));
                }
            }
            if (!live.field) {
                if ((offer.ticket || fieldRequest.ticket) && dialogueObstructed(nullptr)) {
                    offer={};
                    resetField();
                }
                editorFocus();
                exchange();
            } else if (openOfferedService()) return;
            if (awaitHistory()) return;
            readLine();
            if (live.field && !queuedKind.empty() && Clock::now()>=firstInput) {
                auto operation=queuedKind;
                auto input=queuedText;
                cancelQueued();
                if (operation=="ask" && live.field->getOnlyText().asUTF8()==input)
                    submit(live.field);
                else if (operation=="click" && draftsEnabled)
                    request(operation,input);
            }
#ifdef OMWSE_TEST
            trial();
            if (stage<0 && live.field) focus(InputManager::getInstance().getMouseFocusWidget());
#else
            if (live.field) focus(InputManager::getInstance().getMouseFocusWidget());
#endif
            if (live.field && !waiting.id) poll();
        } catch (...) {
            trace("adapter_error");
            try { deactivate(); } catch (...) { disabled=true; }
        }
    }
public:
    void initialize() {
        WidgetManager::getInstance().registerUnlinker(&omwse::style);
        Gui::getInstance().eventFrameStart+=newDelegate(this,&Extension::frame);
        trace("initialized");
    }
    void shutdown() {
        omwse::pageStyle("",false,false,nullptr);
        WidgetManager::getInstance().unregisterUnlinker(&omwse::style);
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
