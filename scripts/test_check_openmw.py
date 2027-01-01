"""Small synthetic binding fragments for the static contract checker."""
from pathlib import Path
import tempfile
import unittest

import check_openmw as api
import dialogue_contract as native


def event_issue(lua_prefix="", native_prefix="", argument="arg", mode="mode"):
    # The hidden prefix in the old callback is not part of the public interface.
    handler = f"""
        local function onUiModeChanged({lua_prefix}arg)
            self:sendEvent("UiModeChanged", {{arg = {argument}, newMode = {mode}}})
        end
        local function unrelated() end
    """
    dispatch = f"callEngineHandlers(mUiModeChanged, {native_prefix}LObject(arg));"
    return api.ui_contract(api.tokens(api.LUA, handler), api.tokens(api.PLAYER, dispatch))


class SourceContractTest(unittest.TestCase):
    def test_both_target_positions(self):
        self.assertIsNone(event_issue())
        self.assertIsNone(event_issue("flag, ", "flag, "))
        self.assertIsNotNone(event_issue("flag, ", ""))
        self.assertIsNotNone(event_issue("", "flag, "))

    def test_discarded_event_fields_fail(self):
        self.assertIsNotNone(event_issue(argument="nil"))
        self.assertIsNotNone(event_issue(mode="unrelated"))
        self.assertIsNotNone(api.ui_contract("", ""))

    def test_comments_and_strings_are_not_bindings(self):
        cpp = api.BINDINGS + "vfsbindings.cpp"
        signature = api.CHECKS[cpp]["openmw.vfs.open"]
        binding = 'api ["open"] = [] {};'
        self.assertRegex(api.tokens(cpp, binding), signature)
        for fake in [f'// {binding}', f'/* {binding} */', 'const char* s = "api[\\"open\\"]=[]";']:
            self.assertNotRegex(api.tokens(cpp, fake), signature)
        for comment in ['-- example', '--[[ example ]]', '--[=[ example ]=]']:
            self.assertEqual(api.tokens(api.LUA, comment), '')

    def test_missing_source_and_changed_contract_are_named(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertIn(f"{api.PLAYER}: missing or unreadable source", api.check(root))
            path = root / api.PLAYER
            path.parent.mkdir(parents=True)
            path.write_text('mOnFrameHandlers { "onUpdate" };', encoding='utf-8')
            failure = f"{api.PLAYER}: missing PLAYER onFrame"
            self.assertIn(failure, api.check(root))
            path.write_text('mOnFrameHandlers { "onFrame" };', encoding='utf-8')
            self.assertNotIn(failure, api.check(root))

    def test_builtin_must_load_in_player_context(self):
        path = 'files/data/builtin.omwscripts'
        pattern = api.CHECKS[path]['PLAYER UI script']
        self.assertRegex(api.tokens(path, 'PLAYER: scripts/omw/ui.lua # live'), pattern)
        for declaration in ['# PLAYER: scripts/omw/ui.lua', 'MENU: scripts/omw/ui.lua']:
            self.assertNotRegex(api.tokens(path, declaration), pattern)


class NativeDialogueTest(unittest.TestCase):
    def test_widget_is_unique_and_typed(self):
        item = '<Widget type="MWList" name="TopicsList"/>'
        for node, valid in [(item, True), (item * 2, False), (f"<!--{item}-->", False),
                            (item.replace("MWList", "Widget"), False)]:
            xml = f'<MyGUI type="Layout">{node}</MyGUI>'
            self.assertEqual(not native.check_widget_layout(xml, {"TopicsList": "MWList"}), valid)

    def test_nested_steps_must_stay_inside_method_in_order(self):
        def check(body):
            return native.check_method(api.tokens("window.cpp", body), "X::f", ("test();", "run();"))
        self.assertIsNone(check("void X::f(){ if(ok){test();} run(); }"))
        for bad in ["void X::f(){ run(); test(); }",
                    "void X::f(){ test(); } void X::g(){run();}",
                    "void X::f(){ test(); /* run(); */ }",
                    'void X::f(){test();const char* s="run();";}',
                    "void X::f(){test();run();", "void X::f(){} void X::f(){test();run();}"]:
            self.assertIsNotNone(check(bad))

    def test_both_refusals_and_funds_are_required(self):
        for method, marker in [
            ("DialogueWindow::onSelectListItem", "!dialogueManager->checkServiceRefused(mCallback.get())"),
            ("DialogueWindow::onSelectListItem", "!dialogueManager->checkServiceRefused(mCallback.get(),"),
            ("TravelWindow::onTravelButtonClick", "if(playerGold<price)return;"),
            ("TravelWindow::addDestination", "toAdd->setEnabled(price<=playerGold);"),
        ]:
            expected = next(group[method] for group in native.METHODS.values() if method in group)
            body = "".join(expected)
            source = method + "(){" + body + "}" * (1 + body.count("{"))
            self.assertIsNone(native.check_method(source, method, expected))
            self.assertIsNotNone(native.check_method(source.replace(marker, ""), method, expected))

    def test_cancel_cannot_commit(self):
        name = "TravelWindow::onCancelButtonClicked"
        code = name + "(){MWBase::Environment::get().getWindowManager()->removeGuiMode(GM_Travel);}"
        expected = ("->removeGuiMode(GM_Travel);",)
        self.assertIsNone(native.check_method(code, name, expected))
        self.assertIsNotNone(native.check_method(code.replace("}", "debit();}"), name, expected))

    def test_cmake_does_not_prove_runtime(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "extern").mkdir()
            (root / "CMakeLists.txt").write_text("find_package(MyGUI 3.4.3 REQUIRED)")
            flags = root / "extern/CMakeLists.txt"
            option = "set(MYGUI_DISABLE_PLUGINS TRUE CACHE BOOL foo)"
            for line, expected in [(option, "present"), ("# " + option, "not detected")]:
                flags.write_text(line)
                report = native.gui_build_requirements(root)
                self.assertEqual(report["system_required"], "3.4.3")
                self.assertEqual(report["bundled_plugin_disable_flag"], expected)
                self.assertEqual(report["actual_linkage"], "unverified")
                self.assertEqual(report["runtime"], "unverified")


if __name__ == '__main__':
    unittest.main()
