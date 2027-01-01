    // The consumer appends text via the game's dialogue-only API. Await its
    // scene-specific acknowledgement before dispatching or recording memory.
    struct Delivery {
        uint64_t id=0;
        std::string scene, role, text;
        EditBox* receiver=nullptr;
        Clock::time_point deadline{};
    };
    Delivery waiting;
    std::string lastAnswer;
    std::string sourceQuestion;
    uint64_t sourceTicket=0;
    Line rewriting;

    bool present(uint64_t id, const std::string& role, const std::string& text) {
        const auto line=lineContext();
        if (!id || waiting.id || !live.endpoint || line.scene.empty() || !sessionActive()
            || text.empty() || snapshot()!=live) return false;
        if (role=="a" && line.scene!=submittedScene) return false;
        if (role=="r" && (line.scene!=rewriting.scene || line.serial!=rewriting.serial)) return false;
        auto* out=receiver("OMWSE_History_v1_"+line.scene);
        if (!out) return false;
        const auto question=role=="r" ? sourceTicket : id;
        const std::string wire=role+" "+std::to_string(id)+" "+std::to_string(question)+" "+encodeLine(text);
        waiting={id,line.scene,role,text,out,Clock::now()+1500ms};
        omwse::rememberRow(role=="q" ? omwse::ink::Role::player : omwse::ink::Role::speaker,text);
        out->setOnlyText(wire);
        out->eventEditTextChange(out);
        return true;
    }

    bool awaitHistory() {
        if (!waiting.id) return false;
        if (!live.field || !live.endpoint || Clock::now()>=waiting.deadline
            || lineContext().scene!=waiting.scene || !sessionActive()
            || receiver("OMWSE_History_v1_"+waiting.scene)!=waiting.receiver) {
            if (waiting.role=="q") {
                cancelTicket();
                if (live.field && lineContext().scene==submittedScene) restoreQuestion();
            }
            waiting={};
            trace("history_expired");
            return true;
        }
        const auto key="OMWSE_Shown_v1_"+waiting.scene+"_"+std::to_string(waiting.id)+"_"+waiting.role;
        if (marker("OMWSE_Shown_v1_",96)!=key) return true;
        if (waiting.role=="q") trace("question_displayed");
        else {
            lastAnswer=waiting.text;
            answerVisible=true;
            omw_presented(waiting.id);
            trace(waiting.role=="r" ? "rewrite_displayed" : "answer_displayed");
        }
        waiting={};
        return false;
    }

    void insert(const std::string& text, bool preview=false) {
        std::string old=live.field->getOnlyText().asUTF8();
        if (!text.empty() && (old.empty() || (old==draft && (!preview || previewDraft)))) {
            live.field->setOnlyText(text);
            draft=text;
            previewDraft=preview;
            if (!preview) InputManager::getInstance().setKeyFocusWidget(live.field);
            trace(preview ? "draft_previewed" : "draft_inserted");
        }
    }
