"""Small synthetic binding fragments for the static contract checker."""
from pathlib import Path
import tempfile
import unittest

import check_openmw as api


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


if __name__ == '__main__':
    unittest.main()
