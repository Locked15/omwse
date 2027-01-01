"""Static checks of native widget contracts, independent of Lua availability."""
from pathlib import Path
import re
import xml.etree.ElementTree as ET


LAYOUTS = {
    "openmw_dialogue_window.layout": {"TopicsList": "MWList", "History": "BookPage"},
    "openmw_travel_window.layout": {
        "CancelButton": "AutoSizedButton", "DestinationsView": "ScrollView", "PlayerGold": "TextBox",
    },
}

# Each sequence has to be present in order in the same function body.
METHODS = {
    "components/widgets/list.cpp": {
        "MWList::redraw": (
            "mScrollView->createWidget<MyGUI::Button>(", "button->setCaption(item.mName);",
            "button->eventMouseButtonClick+=MyGUI::newDelegate(this,&MWList::onItemSelected);",
        ),
        "MWList::onItemSelected": (
            "name=sender->castType<MyGUI::Button>()->getCaption();", "eventItemSelected(name);",
        ),
    },
    "apps/openmw/mwgui/dialogue.cpp": {
        "DialogueWindow::DialogueWindow": (
            'getWidget(mTopicsList,"TopicsList");',
            "mTopicsList->eventItemSelected+=MyGUI::newDelegate(this,&DialogueWindow::onSelectListItem);",
        ),
        "DialogueWindow::onWindowResize": ("updateHistory();",),
        "DialogueWindow::onScrollbarMoved": ("mHistory->setPosition(0,static_cast<int>(pos)*-1);",),
        "DialogueWindow::updateHistory": (
            "mHistory->showPage(book,0);", "viewHeight=mHistory->getParent()->getHeight();",
            "range=std::max(book->getSize().second-viewHeight,size_t(2));", "onScrollbarMoved(mScrollBar,range-1);",
        ),
        "DialogueWindow::updateTopicsPane": (
            "mTopicsList->clear();", "getTransport().empty()",
            'if(travel)mTopicsList->addItem(gmst.find("sTravel")->mValue.getString());',
        ),
        "DialogueWindow::onSelectListItem": (
            "if(mGoodbye||dialogueManager->isInChoice())return;",
            "onTopicActivated(topic);",
            "elseif(!dialogueManager->checkServiceRefused(mCallback.get())){",
            "elseif(topic==sTravel&&!dialogueManager->checkServiceRefused(mCallback.get(),"
            "MWBase::DialogueManager::Travel))MWBase::Environment::get().getWindowManager()->"
            "pushGuiMode(GM_Travel,mPtr);",
        ),
        "DialogueWindow::onTopicActivated": ("->keywordSelected(topicId,mCallback.get());",),
        "DialogueWindow::onChoiceActivated": ("->questionAnswered(id,mCallback.get());",),
    },
    "apps/openmw/mwgui/travelwindow.cpp": {
        "TravelWindow::TravelWindow": (
            'getWidget(mCancelButton,"CancelButton");', 'getWidget(mDestinationsView,"DestinationsView");',
            "mCancelButton->eventMouseButtonClick+=MyGUI::newDelegate(this,&TravelWindow::onCancelButtonClicked);",
        ),
        "TravelWindow::addDestination": (
            "getBarterOffer(mPtr,price,true)", "mDestinationsView->createWidget<MyGUI::Button>(",
            "toAdd->setEnabled(price<=playerGold);", 'toAdd->setUserString("price",std::to_string(price));',
            'toAdd->setUserString("Destination",nameString);', "toAdd->setUserData(pos);",
            "toAdd->eventMouseButtonClick+=MyGUI::newDelegate(this,&TravelWindow::onTravelButtonClick);",
        ),
        "TravelWindow::onTravelButtonClick": (
            'sender->getUserString("price")', "if(playerGold<price)return;",
            ".remove(MWWorld::ContainerStore::sGoldId,price);",
            'sender->getUserString("Destination")', 'sender->getUserString("interior")',
            "removeGuiMode(GM_Travel);", "MWWorld::ActionTeleportaction(cellId,pos,true);",
            "action.execute(player);",
        ),
        "TravelWindow::onCancelButtonClicked": ("->removeGuiMode(GM_Travel);",),
    },
}


def check_widget_layout(source, widgets):
    root = ET.fromstring(source)
    if root.tag != "MyGUI" or root.get("type") != "Layout":
        return ["expected a MyGUI layout"]
    return [f"expected one {kind} named {name}" for name, kind in widgets.items()
            if [w.get("type") for w in root.iter("Widget") if w.get("name") == name] != [kind]]


def check_method(code, method, expected):
    # Input has no comments, and strings containing braces have been elided.
    signature = re.escape(method) + r"\([^;{}]*?\)[^;{}]*?\{"
    matches = list(re.finditer(signature, code))
    if len(matches) != 1:
        return f"expected one definition of {method}"
    begin = matches[0].end()
    depth = 1
    for end in range(begin, len(code)):
        depth += (code[end] == "{") - (code[end] == "}")
        if depth == 0:
            break
    if depth:
        return f"unterminated {method}"
    body = code[begin:end]
    if method == "TravelWindow::onCancelButtonClicked" and body != (
            "MWBase::Environment::get().getWindowManager()->removeGuiMode(GM_Travel);"):
        return f"{method}: cancellation behavior changed"
    offset = 0
    for step in expected:
        at = body.find(step, offset)
        if at < 0:
            return f"{method}: missing or reordered {step}"
        offset = at + len(step)
    return None


def check(root: Path, tokens):
    errors = []
    for filename, widgets in LAYOUTS.items():
        path = root / "files/data/mygui" / filename
        try:
            issues = check_widget_layout(path.read_text(encoding="utf-8"), widgets)
        except (OSError, UnicodeError, ET.ParseError):
            issues = ["invalid or missing layout"]
        errors.extend(f"{filename}: {issue}" for issue in issues)
    for path, methods in METHODS.items():
        try:
            code = tokens(path, (root / path).read_text(encoding="utf-8"))
        except (OSError, UnicodeError):
            errors.append(f"{path}: missing or unreadable source")
            continue
        for method, expected in methods.items():
            issue = check_method(code, method, expected)
            if issue:
                errors.append(f"{path}: {issue}")
    return errors


def gui_build_requirements(root: Path):
    """Report source configuration, never infer what the installed game links."""
    def cmake(path):
        text = (root / path).read_text(encoding="utf-8")
        return "\n".join(line.partition("#")[0] for line in text.splitlines())

    project = cmake("CMakeLists.txt")
    external = cmake("extern/CMakeLists.txt")
    system = re.search(r"find_package\(MyGUI\s+(\d+\.\d+\.\d+)\b", project)
    bundled = re.search(r"/MyGUI/mygui/archive/refs/tags/(?:MyGUI|v)(\d+\.\d+\.\d+)\.zip", external)
    disabled = re.search(r"set\(MYGUI_DISABLE_PLUGINS\s+(?:TRUE|ON|1)\b", external, re.I)
    return {
        "system_required": system[1] if system else "unknown",
        "bundled_source": bundled[1] if bundled else "unknown",
        "bundled_plugin_disable_flag": "present" if disabled else "not detected",
        "actual_linkage": "unverified",
        "runtime": "unverified",
    }
