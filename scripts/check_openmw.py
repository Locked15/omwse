"""Static OpenMW source contract. Never execute upstream scripts or build the engine."""
import argparse
import json
from pathlib import Path
import re
import sys

import dialogue_contract


LUA = "files/data/scripts/omw/ui.lua"
BINDINGS = "apps/openmw/mwlua/"
PLAYER = BINDINGS + "playerscripts.hpp"

# Require actual registrations and dispatch sites, not just LuaDoc declarations.
# Whitespace between tokens is ignored. Keep both supported upstream signatures.
CHECKS = {
    "apps/openmw/mwgui/bookpage.cpp": {
        "whole book allocation": r'newBook->visitRuns\(0,0x7FFFFFFF,CreateActiveFormat\(this\)\);',
        "vertex budget": r'mCountVertex\+=run\.mPrintableChars\*6;',
        "per-draw margins": (r'clipTop=static_cast<float>\(croppedParent->_getMarginTop\(\)\);'
                             r'clipLeft=static_cast<float>\(croppedParent->_getMarginLeft\(\)\);'
                             r'clipRight=static_cast<float>\(croppedParent->getWidth\(\)-croppedParent->_getMarginRight\(\)\);'
                             r'clipBottom=static_cast<float>\(croppedParent->getHeight\(\)-croppedParent->_getMarginBottom\(\)\);'),
        "page draw": (r'RenderXformrenderXform\(mCroppedParent,textFormat\.mRenderItem->getRenderTarget\(\)->getInfo\(\)\);'
                      r'[^{}]*mBook->visitRuns\(visitTop,visitBottom,textFormat\.mFont,RenderRun\(this,glyphStream\)\);'
                      r'textFormat\.mRenderItem->setLastVertexCount\(glyphStream\.end\(\)-vertices\);'),
    },
    "apps/launcher/maindialog.cpp": {
        "save before detached Play": (r'voidLauncher::MainDialog::play\(\)\{if\(!writeSettings\(\)\)'
                                      r'(?:(?!voidLauncher::).)*?mGameInvoker->startProcess\('
                                      r'QLatin1String\("openmw"\),true\)'),
    },
    "components/process/processinvoker.cpp": {
        "sibling executable": r'QDirdir\(QCoreApplication::applicationDirPath\(\)\);path=dir.absoluteFilePath\(path\);',
        "detached launch": r'if\(detached\)\{if\(!mProcess->startDetached\(path,arguments\)\)',
    },
    "files/data/builtin.omwscripts": {
        "PLAYER UI script": r"(?m)^PLAYER:scripts/omw/ui\.lua$",
    },
    LUA: {
        "I.UI": r'interfaceName=["\']UI["\'],interface=\{',
        "I.UI.getMode": r'[{,]getMode=function\(\)returnmodeStack\[#modeStack\]end',
        "UI engine callback": r'_onUiModeChanged=onUiModeChanged\b',
    },
    "components/lua/scriptscontainer.cpp": {
        "openmw.interfaces": r'addPackage\("openmw\.interfaces",',
    },
    "components/lua/storage.cpp": {
        "playerSection": (r'initPlayerPackage\((?:(?!LuaStorage::init).)*?'
                          r'res\["playerSection"\]=\[[^;]*getMutableSection\('),
        "storage lifetime": r'res\["LIFE_TIME"\]=[^;]*"GameSession",Section::LifeTime::GameSession',
        **{f"storage.{name}": rf'sview\["{name}"\]=\[' for name in ("get", "set", "setLifeTime")},
    },
    "apps/openmw/mwgui/windowmanagerimp.cpp": {
        "window target forwarding": r'getLuaManager\(\)->uiModeChanged\(arg\)',
    },
    BINDINGS + "luabindings.cpp": {
        "openmw.core": r'"openmw\.core",initCorePackage\(',
        "openmw.vfs": r'"openmw\.vfs",initVFSPackage\(',
        "openmw.types": r'"openmw\.types",initTypesPackage\(',
    },
    BINDINGS + "corebindings.cpp": {
        "core.getRealTime": r'api\["getRealTime"\]=\[',
    },
    BINDINGS + "uibindings.cpp": {
        "Dialogue mode": r'GM_Dialogue,"Dialogue"',
    },
    BINDINGS + "vfsbindings.cpp": {
        "openmw.vfs.open": r'api\["open"\]=\[',
        "VFS read": r'fileHandle\["read"\]=\[',
        "bounded VFS read": r'=readCharactersFromFile\(',
        "VFS close": r'fileHandle\["close"\]=\[',
    },
    PLAYER: {
        "PLAYER onFrame": r'mOnFrameHandlers\{"onFrame"\}',
        "PLAYER frame dispatch": r'callEngineHandlers\(mOnFrameHandlers,\w+\)',
        "PLAYER UI handler": r'mUiModeChanged\{"_onUiModeChanged"\}',
        "PLAYER handler registration": r'registerEngineHandlers\(\{[^}]*&mOnFrameHandlers[^}]*&mUiModeChanged',
    },
    BINDINGS + "luamanagerimp.cpp": {
        "openmw.storage": r'mPlayerPackages\["openmw\.storage"\]=LuaUtil::LuaStorage::initPlayerPackage\(',
        "PLAYER frame update": r'playerScripts->onFrame\(',
        "PLAYER UI argument": r'playerScripts->uiModeChanged\(argId[,)]',
    },
    BINDINGS + "localscripts.cpp": {
        "openmw.self": r'addPackage\("openmw\.self",',
        "self.object": r'selfAPI\["object"\]=',
        "self inherits local object methods": r'new_usertype<SelfObject>\([^;]*sol::bases<LObject[,>]',
    },
    BINDINGS + "objectbindings.cpp": {
        "local object bindings": r'initObjectBindings<LObject>\(',
        "self.sendEvent": r'objectT\["sendEvent"\]=\[[^;]*addLocalEvent\(',
        **{f"object.{name}": rf'objectT\["{name}"\]=' for name in ("id", "recordId", "isValid", "cell")},
        "local object.enabled": r'objectT\["enabled"\]=sol::readonly_property',
    },
    BINDINGS + "types/types.cpp": {
        "types.NPC": r'addNpcBindings\(addType\(ObjectTypeName::NPC,[^;]*ObjectTypeName::Actor\)',
        "types.NPC.objectIsInstance": r'table\["objectIsInstance"\]=\[',
    },
    BINDINGS + "types/npc.cpp": {
        "NPC.record": r'addRecordFunctionBinding<ESM::NPC>\(',
        "NPC.record.name": r'record\["name"\]=sol::readonly_property',
        "NPC.stats": r'addNpcStatsBindings\(',
    },
    BINDINGS + "recordstore.hpp": {
        "record lookup": r'table\["record"\]=sol::overload\(',
    },
    BINDINGS + "types/actor.cpp": {
        "Actor.isDead": r'actor\["isDead"\]=\[',
    },
    BINDINGS + "stats.cpp": {
        "NPC inherited stats": r'npc\["baseType"\]\["stats"\]',
        "NPC stats table": r'npc\["stats"\]=',
        "Actor.stats.attributes": r'stats\["attributes"\]=',
        "attribute access": r'attributes\[[^;]*\]=addIndexedAccessor<AttributeStat>',
        "attribute.modified": r'attributeStatT\["modified"\]=',
    },
}


def tokens(path, source):
    if path.endswith(".omwscripts"):
        return "\n".join("".join(line.partition("#")[0].split()) for line in source.splitlines())
    comments = (r'--\[(=*)\[.*?\]\1\]|--[^\n]*' if path.endswith(".lua")
                else r'/\*.*?\*/|//[^\n]*')
    # Preserve quoted field names while discarding comments and quoted examples.
    quoted = r"""(?:"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')"""

    def clean(match):
        value = match[0]
        if value[0] in ('"', "'"):
            return value if re.fullmatch(r"""["'][.\w]+["']""", value) else '""'
        return ''
    source = re.sub(quoted + '|' + comments, clean, source, flags=re.S)
    return "".join(source.split())


def ui_contract(lua, player):
    # 0.52 sends a flag before the object. Master removed the flag.
    callback = re.search(r'localfunctiononUiModeChanged\(([^)]*)\)(.*?)(?=localfunction|$)', lua)
    dispatch = re.search(r'callEngineHandlers\(mUiModeChanged,([^;]*?)LObject\(arg\)\)', player)
    if not callback or not dispatch:
        return "missing object dispatch for UiModeChanged"
    params = callback[1].split(',')
    if params[-1] != 'arg' or len(params) != dispatch[1].count(',') + 1:
        return "UiModeChanged argument position changed"
    payload = re.search(r'''self:sendEvent\(["']UiModeChanged["'],\{([^{}]*)\}\)''', callback[2])
    fields = payload[1].split(',') if payload else []
    forwarded = [f for f in fields if f.startswith(('arg=', 'newMode='))]
    if sorted(forwarded) != ["arg=arg", "newMode=mode"]:
        return "UiModeChanged must forward newMode and arg"
    return None


def check(root):
    errors = []
    code = {}
    for path, contracts in CHECKS.items():
        try:
            code[path] = tokens(path, (root / path).read_text(encoding="utf-8"))
        except (OSError, UnicodeError):
            errors.append(f"{path}: missing or unreadable source")
            continue
        for label, pattern in contracts.items():
            if not re.search(pattern, code[path]):
                errors.append(f"{path}: missing {label}")
    if LUA in code and PLAYER in code:
        issue = ui_contract(code[LUA], code[PLAYER])
        if issue:
            errors.append(f"{LUA}: {issue}")
    errors.extend(dialogue_contract.check(root, tokens))
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='root of an OpenMW source checkout')
    root = parser.parse_args().source
    errors = check(root)
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    try:
        print("MyGUI source requirements:", json.dumps(dialogue_contract.gui_build_requirements(root)))
    except (OSError, UnicodeError):
        print("MyGUI source configuration unavailable", file=sys.stderr)
        return 1
    print("OpenMW Lua and native dialogue source checks passed. Runtime capabilities unverified.")
    return 0


if __name__ == '__main__':
    sys.exit(main())
