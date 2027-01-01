// Built only into the explicit acceptance fixture. Never ship this with a mod.
    int stage=0;
    bool topicDispatched=false, expectRewrite=false;
    size_t turn=0;
    std::string sceneId;
    std::vector<std::string> markers;
    bool poor=false, branches=false;
    Clock::time_point changed=Clock::now();
    std::string price,question,carrier,followup,previous;
    std::vector<std::string> steps;
#ifdef _WIN32
    std::unique_ptr<std::FILE,decltype(&std::fclose)> blocked{nullptr,&std::fclose};
#endif
    Widget* findAction(Widget* w,int depth) {
        if (depth<=0 || !usable(w)) return nullptr;
        auto* id=w->getUserData<std::string>(false);
        if (id && *id=="options") return w;
        for (size_t i=0;i<w->getChildCount();++i)
            if (auto* action=findAction(w->getChildAt(i),depth-1)) return action;
        return nullptr;
    }
    Clock::time_point inspectionEnd{};
    void notifyObserver(const std::string& value) {
        if (auto* capture=receiver("OMWSE_Inspect_v1")) {
            capture->setOnlyText(value);
            capture->eventEditTextChange(capture);
        }
    }
    int attempts=0;
    void trial() {
        auto now=Clock::now();
#ifdef _WIN32
        if (blocked && now-changed>=260ms) blocked.reset();
#endif
        if (stage<0 || now-changed<((stage==30 || stage==31) ? 300ms : 700ms)) return;
        auto move=[&](int next,const std::string& msg) {
            trace("trial "+msg);
            stage=next;
            changed=now;
        };
        if (stage==0) {
            std::ifstream config("OMWSE/trial.txt");
            if (!std::getline(config,carrier) || !std::getline(config,question)
                || carrier.empty() || question.empty()) return move(-1,"disabled");
            std::getline(config,followup);
            poor=std::filesystem::is_regular_file("OMWSE/poor.flag");
            if (followup=="@inspect") {
                if (carrier!="@scene" || !std::getline(config,followup) || followup.empty())
                    return move(-1,"disabled");
                inspectionEnd=now+45s;
                return move(80,"inspect");
            }
            if (followup=="@settings") return move(20,"settings");
            if (followup=="@persuade") return move(30,"persuade");
            if ((followup=="@walk" || followup=="@branch") && carrier=="@scene") {
                branches=followup=="@branch";
                std::string marker;
                while (markers.size()<16 && std::getline(config,marker) && !marker.empty()) {
                    if (marker.size()>24 || marker.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")!=std::string::npos
                        || std::find(markers.begin(),markers.end(),marker)!=markers.end()) return move(-1,"disabled");
                    markers.push_back(marker);
                }
                if (markers.empty() || !std::getline(config,followup) || followup.empty()
                    || question.find("{}")==std::string::npos) return move(-1,"disabled");
                if (branches && markers.size()!=4) return move(-1,"disabled");
                return move(70,branches ? "branch" : "walk");
            }
            if (followup=="@topic" || followup=="@rewrite") {
                expectRewrite=followup=="@rewrite";
                if (!std::getline(config,followup) || followup.empty()) return move(-1,"disabled");
                return move(60,"topic_pair");
            }
            if (followup=="@ask") {
                std::string line;
                while (steps.size()<7 && std::getline(config,line) && !line.empty())
                    steps.push_back(line);
                return move(50,"ask");
            }
            if (followup=="@draft") return move(40,"draft");
            move(1,"armed");
        } else if (stage>=80 && stage<=87) {
            // One fresh fixture scene, no automatic reopening, no auto-quit.
            if (now>inspectionEnd || (stage!=80 && (!live.field || live.actor!=carrier
                    || lineContext().scene!=sceneId))) {
                notifyObserver("stop");
                return move(-1,"inspect_aborted");
            }
            if (!live.field || !live.endpoint || ticket || now<firstInput || !queuedKind.empty()) return;
            if (stage==80) {
                if (!receiver("OMWSE_Inspect_v1") || lineContext().scene.empty()) return;
                const Item* chosen=nullptr;
                for (const auto& item:live.items) {
                    if (item.kind!="topic" || !usable(item.capture)) continue;
                    if (!chosen || item.label==question) chosen=&item;
                }
                if (!chosen) return;
                question=chosen->label;
                carrier=live.actor;
                sceneId=lineContext().scene;
                focus(chosen->capture);
                return move(81,"inspect_topic");
            }
            if (stage==81) {
                for (const auto& item:live.items) {
                    if (item.label!=question || item.kind!="topic" || !usable(item.capture)) continue;
                    focus(item.capture);
                    if (prepared.empty()) return;
                    if (!previewDraft || live.field->getOnlyText().asUTF8()!=prepared)
                        return move(-1,"inspect_missing_preview");
                    previous=prepared;
                    item.capture->eventMouseButtonClick(item.capture);
                    return move(82,"inspect_pinned");
                }
            } else if (stage==82 || stage==84) {
                if (stage==82 && (previewDraft || live.field->getOnlyText().asUTF8()!=previous))
                    return move(-1,"inspect_modified");
                if (stage==84) {
                    if (now-changed<1600ms || !live.field->getOnlyText().empty()) return;
                    live.field->setOnlyText(previous);
                }
                live.field->eventEditTextChange(live.field);
                topicDispatched=false;
                move(stage+1,stage==82?"inspect_on":"inspect_off");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==83 || stage==85) {
                if (!topicDispatched || !expected.scene.empty() || now-changed<2200ms) return;
                trace(answerVisible ? "trial inspect_rewrite" : "trial inspect_base");
                if (stage==85 && answerVisible) {
                    notifyObserver("stop");
                    return move(-1,"inspect_unexpected_rewrite");
                }
                notifyObserver(stage==83?"off":"on");
                move(stage+1,"inspect_switch");
            } else if (stage==86) {
                if (now-changed<1600ms || !live.field->getOnlyText().empty()) return;
                live.field->setOnlyText(followup);
                live.field->eventEditTextChange(live.field);
                move(87,"inspect_followup");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==87 && answerVisible) {
                notifyObserver("stop");
                move(-1,"inspect_handoff");
            }
        } else if (stage==20) {
            auto roots=Gui::getInstance().getEnumerator();
            while (roots.next()) {
                auto* option=findAction(roots.current(),6);
                if (!option) continue;
                move(21,"options");
                option->eventMouseButtonClick(option);
                return;
            }
        } else if (stage==21 || stage==22) {
            auto* dialog=windowFor("SettingsTab");
            if (!dialog) return;
            auto* tabs=child(dialog,"SettingsTab")->castType<TabControl>(false);
            if (!tabs) return move(-1,"missing_tabs");
            for (size_t i=0;i<tabs->getItemCount();++i) {
                auto* tab=tabs->getItemAt(i);
                auto* list=child(tab,"ScriptList",8);
                if (!list) continue;
                if (stage==21) {
                    tabs->setIndexSelected(i);
                    return move(22,"scripts");
                }
                auto* pages=list->castType<ListBox>(false);
                if (!usable(pages)) return;
                for (size_t j=0;j<pages->getItemCount();++j) {
                    if (pages->getItemNameAt(j).asUTF8()!=question) continue;
                    pages->setIndexSelected(j);
                    pages->eventListMouseItemActivate(pages,j);
                    return move(-1,"page_selected");
                }
                return move(-1,"missing_page");
            }
        } else if (stage==30 || stage==31) {
            if (stage==31) {
                auto* dialog=windowFor("TauntButton");
                auto* taunt=child(dialog,"TauntButton");
                if (!usable(taunt)) return;
                move(++attempts>=65?-1:30,"taunt");
                taunt->eventMouseButtonClick(taunt);
                return;
            }
            if (!live.field || live.actor!=carrier || ticket) return;
            if (std::none_of(live.items.begin(),live.items.end(),[](const auto& i){return i.kind=="persuasion";}))
                return move(-1,"no_persuasion");
            live.field->setOnlyText(question);
            move(31,"provoke");
            live.field->eventEditSelectAccept(live.field);
        } else if (stage>=70 && stage<=75) {
            if (stage==75) {
                if (!live.field) move(turn<markers.size() ? 70 : -1,"walk_closed");
                return;
            }
            if (!live.field || ticket || !queuedKind.empty() || now<firstInput) return;
            auto current=lineContext().scene;
            if (stage==70) {
                if (current.empty() || current==sceneId) return;
                sceneId=current;
                carrier=live.actor;
            }
            if (live.actor!=carrier || current!=sceneId) return move(-1,"walk_changed");
            if (stage==70 || stage==72) {
                const bool introduce=stage==70 ? (!branches || turn==0) : (branches && turn!=0);
                auto input=introduce ? question : followup;
                if (introduce) input.replace(input.find("{}"),2,markers[turn]);
                live.field->setOnlyText(input);
                live.field->eventEditTextChange(live.field);
                answerVisible=false;
                move(stage+1,"walk_submit");
                live.field->eventEditSelectAccept(live.field);
                return;
            }
            if (!answerVisible || lastAnswer.empty()) return;
            if (stage==71 || stage==73) {
                std::string text=lastAnswer;
                if (branches) {
                    if (auto* capture=receiver("Harness_Chronicle_Shot")) {
                        capture->setOnlyText(std::to_string(turn*2+(stage==71 ? 1 : 2)));
                        capture->eventEditTextChange(capture);
                    }
                    if ((stage==71 && turn!=0) || (stage==73 && turn==0)) {
                        const bool known=text.find(markers[0])!=std::string::npos;
                        bool leak=false;
                        for (size_t i=1;i<markers.size();++i)
                            if (text.find(markers[i])!=std::string::npos) leak=true;
                        trace(!leak && known==(turn!=2) ? "trial branch_match" : "trial branch_mismatch");
                    }
                } else {
                    for (size_t i=0;i<turn;++i)
                        if (text.find(markers[i])!=std::string::npos) trace("trial walk_other_marker");
                    if (stage==73 && text.find(markers[turn])!=std::string::npos) trace("trial walk_recalled");
                }
                return move(stage+1,"walk_answer");
            }
            auto* bye=child(live.window,"ByeButton");
            if (!usable(bye)) return;
            ++turn;
            move(75,"walk_goodbye");
            bye->eventMouseButtonClick(bye);
        } else if (stage==60 || stage==61) {
            if (!live.field || live.actor!=carrier || ticket || !queuedKind.empty()) return;
            if (stage==61 && (!topicDispatched || answerVisible!=expectRewrite || !live.field->getOnlyText().empty())) return;
            if (stage==61 && expectRewrite) {
                trace("trial rewrite_visible");
                answerVisible=false;
            }
            const bool first=stage==60;
            live.field->setOnlyText(first ? question : followup);
            live.field->eventEditTextChange(live.field);
            move(first ? 61 : 51,first ? "topic_submit" : "after_topic");
            live.field->eventEditSelectAccept(live.field);
        } else if (stage==50 || stage==51 || stage==52) {
            if (!live.field || live.actor!=carrier || ticket) return;
            if (stage==50) {
                live.field->setOnlyText(question);
                move(51,"ask_submit");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==51 && answerVisible) {
                if (!steps.empty()) {
                    question=steps.front();
                    steps.erase(steps.begin());
                    move(50,"answer_visible");
                } else move(52,"answer_visible");
            } else if (stage==52) {
                auto* bye=child(live.window,"ByeButton");
                if (!usable(bye)) return;
                move(-1,"goodbye");
                bye->eventMouseButtonClick(bye);
            }
        } else if (stage==40 || stage==41) {
            if (!live.field || live.actor!=carrier) return;
            if (stage==40) {
                for (const auto& item:live.items) {
                    if (item.label!=question || !usable(item.capture)) continue;
                    move(41,"click_topic");
                    item.capture->eventMouseButtonClick(item.capture);
                    return;
                }
                return move(-1,"topic_missing");
            }
            if (ticket) return;
            const auto text=live.field->getOnlyText().asUTF8();
            if (text.empty() || text==question || text==question+"?" || text!=draft)
                return move(-1,"draft_missing");
            move(-1,"draft_present");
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
                    if (live.field->getOnlyText().asUTF8()!=prepared || !previewDraft)
                        return move(-1,"preview_missing");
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
                move(stage==3?(followup.empty()?4:10):6,"send");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==10 && !ticket) {
                live.field->setOnlyText(followup);
                live.field->eventEditTextChange(live.field);
#ifdef _WIN32
                blocked.reset(_fsopen("OMWSE/response.txt","ab",_SH_DENYRW));
                if (!blocked) return move(-1,"lock_failed");
#endif
                move(11,"second");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==11 && !ticket) {
                previous=lastAnswer;
                if (previous.empty() || !answerVisible) return move(-1,"second_missing");
                live.field->setOnlyText(question);
                live.field->eventEditTextChange(live.field);
                // Simulate a fresh snapshot after rebuilding the topic list.
                live.items.clear();
                move(12,"refresh");
            } else if (stage==12) {
                focus(hit);
                if (lastAnswer!=previous ||
                    live.field->getOnlyText().asUTF8()!=question)
                    return move(-1,"text_lost");
                move(13,"retained");
                live.field->eventEditSelectAccept(live.field);
            } else if (stage==13 && !ticket) {
                move(-1,"continued");
            }
        }
    }
