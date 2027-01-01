#include <cassert>
#include "../native/ink.hpp"
namespace omwse { void rememberRow(ink::Role,const std::string&) {} }
#include <chrono>
#include <cstdint>
#include <string>
using namespace std::chrono_literals;
struct Clock {
    using time_point=std::chrono::milliseconds;
    static inline time_point time{};
    static time_point now() { return time; }
};
struct EditBox {
    std::string text;
    auto& getOnlyText() { return *this; }
    auto asUTF8() const { return text; }
    void setOnlyText(const std::string& value) { text=value; }
    void eventEditTextChange(EditBox*) {}
};
struct InputManager {
    static InputManager& getInstance() { static InputManager i; return i; }
    EditBox* focused=nullptr;
    void setKeyFocusWidget(EditBox* v) { focused=v; }
};
struct View {
    EditBox *field, *endpoint;
    bool operator==(const View&) const = default;
};
struct Context { std::string scene="17", serial="2"; };
struct Fixture {
    EditBox input,endpoint,history;
    View live{&input,&endpoint};
    using Line=Context; Context line;
    uint64_t receipt=0;
    bool answerVisible=false, cancelled=false, restored=false, previewDraft=false;
    std::string submittedScene="17",ack,draft;
    Context lineContext() {return line;}
    View snapshot() {return live;}
    bool sessionActive(){return true;}
    std::string encodeLine(const std::string& text){return text;}
    EditBox* receiver(const std::string& id){return id=="OMWSE_History_v1_17" ? &history : nullptr;}
    std::string marker(const std::string&,int){return ack;}
    void cancelTicket(){cancelled=true;}
    void restoreQuestion(){restored=true;}
    void omw_presented(uint64_t id){receipt=id;}
    void trace(const std::string&){}
#include "../native/transcript.inc"
};
int main(){
    Fixture f; f.sourceTicket=4;
    f.insert("First",true);
    assert(f.input.text=="First" && !InputManager::getInstance().focused);
    f.insert("Second",true);
    f.insert("Second");
    assert(f.input.text=="Second" && InputManager::getInstance().focused==&f.input);
    f.insert("Other",true);
    assert(f.input.text=="Second");
    f.input.text="Edited";
    f.insert("Late");
    assert(f.input.text=="Edited" && f.history.text.empty() && !f.receipt);
    assert(f.present(4,"q",f.input.text));
    assert(f.history.text=="q 4 4 Edited");
    assert(f.awaitHistory() && !f.present(4,"a","Early"));
    f.ack="OMWSE_Shown_v1_16_4_q";
    assert(f.awaitHistory());
    f.ack="OMWSE_Shown_v1_17_4_q";
    assert(!f.awaitHistory() && !f.receipt && !f.answerVisible);
    assert(f.present(5,"r","Reply") && f.history.text=="r 5 4 Reply");
    assert(f.awaitHistory() && !f.receipt);
    f.ack="OMWSE_Shown_v1_17_5_r";
    assert(!f.awaitHistory() && f.receipt==5 && f.answerVisible && f.lastAnswer=="Reply");
    f.line.serial="3";
    assert(!f.present(6,"r","Stale"));
    assert(f.present(7,"q","Next"));
    Clock::time+=1501ms;
    assert(f.awaitHistory() && f.cancelled && f.restored && !f.waiting.id);
    assert(f.present(8,"a","Reply"));
    f.line.scene="18";
    f.ack="OMWSE_Shown_v1_17_8_a";
    assert(f.awaitHistory() && f.receipt==5 && !f.waiting.id);
}
