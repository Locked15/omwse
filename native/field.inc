    // One exchange can be active, either in the dialogue or in the world.
    // The widget name is a snapshot, not an instruction to select a button.
    struct Field {
        uint64_t ticket=0;
        EditBox* receiver=nullptr;
        std::string name, actor;
        Clock::time_point deadline{};
    };
    struct Offer {
        uint64_t ticket=0;
        std::string actor, service;
        Clock::time_point deadline{};
    };
    Field fieldRequest;
    Offer offer;
    uint64_t lastField=0;
    Clock::time_point checkField{};

    void resetField() {
        if (fieldRequest.ticket) omw_cancel(fieldRequest.ticket);
        fieldRequest={};
    }
    std::string marker(std::string_view prefix, size_t limit) {
        auto roots=Gui::getInstance().getEnumerator();
        std::string name;
        while (roots.next()) {
            auto* w=roots.current();
            const auto& id=w->getName();
            if (!id.starts_with(prefix)) continue;
            if (!name.empty() || w->getVisible() || id.size()>limit) return {};
            name=id;
        }
        return name;
    }
    // A disabled, ambiguous or incomplete first dialogue also consumes the offer.
    bool dialogueObstructed(Window* allowed) {
        if (InputManager::getInstance().isModalAny()) return true;
        auto roots=Gui::getInstance().getEnumerator();
        while (roots.next()) {
            auto* w=roots.current()->castType<Window>(false);
            if (w && w!=allowed && w->getInheritedVisible() && child(w,"TopicsList")) return true;
        }
        return false;
    }
    void exchange() {
        auto now=Clock::now();
        if (now<checkField) return;
        checkField=now+(fieldRequest.ticket ? 35ms : 80ms);
        auto name=marker("OMWSE_Field_v1_",35200);
        if (name.empty() || ticket || dialogueObstructed(nullptr) || !omw_active()
            || marker("OMWSE_Dialogue_v1_",32100)!="OMWSE_Dialogue_v1_"+settings) {
            resetField();
            return;
        }
        auto* endpoint=receiver(name);
        if (fieldRequest.ticket && (fieldRequest.receiver!=endpoint || fieldRequest.name!=name)) resetField();
        if (!endpoint) return;
        if (!fieldRequest.ticket) {
            auto input=omwse_field::parse(name,settings);
            if (input.serial<=lastField) return;
            lastField=input.serial;
            offer={};
            auto key=omw_request("field",input.actor.c_str(),input.query.c_str(),0,nullptr,nullptr);
            if (key) {
                fieldRequest={key,endpoint,name,input.actor,now+6s};
                trace("field_sent");
            }
            return;
        }
        std::array<char,2049> text{};
        std::array<char,161> message{};
        int32_t index=-1;
        auto id=fieldRequest.ticket;
        auto status=omw_poll_v2(id,&index,text.data(),text.size(),message.data(),message.size());
        if (!status && now<fieldRequest.deadline) return;
        auto actor=fieldRequest.actor;
        bool current=now<fieldRequest.deadline;
        resetField();
        if (!current || status!=1 || !text[0] || index!=-1 || !sessionActive()
            || receiver(name)!=endpoint || dialogueObstructed(nullptr)) return;
        std::string payload=message.data();
        auto service=omwse_field::service(id,payload);
        if (!service.empty()) offer={id,actor,service,now+20s};
        std::string wire=std::to_string(id)+" "+encodeLine(text.data())+" "+encodeLine(payload);
        endpoint->setOnlyText(wire);
        endpoint->eventEditTextChange(endpoint);
        trace("field_delivered");
    }

    // Only the first new window after a confirmed offer is eligible. The
    // player script supplies a second, actor-bound consent signal. No item
    // or destination is chosen here, even on an accepted service.
    bool openOfferedService() {
        if (!offer.ticket) return false;
        auto now=Clock::now();
        if (dialogueObstructed(live.window) || now>offer.deadline || live.actor!=offer.actor || ticket || !queuedKind.empty()
            || !live.field->getOnlyText().empty()) { offer={}; return false; }
        if (now<firstInput) return false;
        const auto accepted=offer;
        offer={};
        const auto permit=marker("OMWSE_Permit_v1_",96);
        if (!live.endpoint || !sessionActive()
            || !omwse_field::permitted(permit,accepted.ticket,lineContext().scene,accepted.service)
            || snapshot()!=live) return false;
        Button* button=nullptr;
        for (const auto& item:live.items) {
            if (item.kind!=accepted.service) continue;
            if (button || !usable(item.button) || classify(item.label)!=accepted.service) return false;
            button=item.button;
        }
        if (!button) { trace("field_service_unavailable"); return false; }
        trace("field_service "+accepted.service);
        clear();
        button->eventMouseButtonClick(button);
        return true;
    }
