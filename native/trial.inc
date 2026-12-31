// Built only into the explicit acceptance fixture. Never ship this with a mod.
    int stage=0;
    bool poor=false;
    Clock::time_point changed=Clock::now();
    std::string price,question,carrier;
    void trial() {
        auto now=Clock::now();
        if (stage<0 || now-changed<700ms) return;
        auto move=[&](int next,const std::string& msg) {
            trace("trial "+msg);
            stage=next;
            changed=now;
        };
        if (stage==0) {
            std::ifstream config("OMWSE/trial.txt");
            if (!std::getline(config,carrier) || !std::getline(config,question)
                || carrier.empty() || question.empty()) return move(-1,"disabled");
            poor=std::filesystem::is_regular_file("OMWSE/poor.flag");
            move(1,"armed");
        } else if (stage==4 || stage==6) {
            auto* travel=windowFor("DestinationsView");
            if (!travel || live.field) return;
            auto* view=child(travel,"DestinationsView");
            Widget* destination=nullptr;
            for (size_t i=0;i<view->getChildCount();++i) {
                auto* item=view->getChildAt(i);
                if (item->getUserString("Destination")!="Balmora" || !item->getInheritedVisible()) continue;
                if (destination) return move(-1,"ambiguous");
                destination=item;
            }
            if (!destination || destination->getUserString("interior")!="n") return move(-1,"route_missing");
            std::string fare(destination->getUserString("price"));
            if (fare.empty() || fare.size()>4 || fare[0]=='0' ||
                fare.find_first_not_of("0123456789")!=std::string::npos) return move(-1,"bad_price");
            if (destination->getInheritedEnabled()==poor) return move(-1,"unexpected_availability");
            if (stage==4) {
                auto* cancel=child(travel,"CancelButton");
                if (!usable(cancel)) return move(-1,"no_cancel");
                price=fare;
                move(poor ? -1 : 5,(poor ? "disabled price=" : "cancel price=")+fare);
                cancel->eventMouseButtonClick(cancel);
            } else {
                if (price!=fare) return move(-1,"price_changed");
                move(-1,"confirm price="+fare);
                destination->eventMouseButtonClick(destination);
            }
        } else if (live.field) {
            if (live.actor!=carrier) return move(-1,"wrong_actor");
            auto row=std::find_if(live.items.begin(),live.items.end(),[](const auto& i){return i.kind=="travel";});
            if (row==live.items.end()) return move(-1,"no_travel");
            auto* cover=row->capture;
            auto* hit=LayerManager::getInstance().getWidgetFromPoint(
                cover->getAbsoluteLeft()+10,cover->getAbsoluteTop()+cover->getHeight()/2);
            if (hit!=cover) return move(-1,"wrong_hit");
            if (stage==1) {
                focus(hit);
                if (!prepared.empty()) {
                    move(2,"hover_verified");
                    hit->eventMouseButtonClick(hit);
                }
            } else if (stage==2) {
                if (draft.empty() || live.field->getOnlyText().asUTF8()!=draft)
                    return move(-1,"no_draft");
                live.field->setOnlyText(question);
                live.field->eventEditTextChange(live.field);
                move(3,"edited");
            } else if (stage==3 || stage==5) {
                if (stage==5) live.field->setOnlyText(question);
                if (live.field->getOnlyText().asUTF8()!=question) return move(-1,"edit_lost");
                move(stage==3?4:6,"send");
                live.field->eventEditSelectAccept(live.field);
            }
        }
    }
