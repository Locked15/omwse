"""Offline checks for the build-local MyGUI source generator."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from integrate_mygui import generate


class Integration(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.source = root / 'SDK' / 'MyGUI_Gui.cpp'
        self.output = root / 'build' / 'MyGUI_Gui.cpp'
        self.source.parent.mkdir()
        self.source.write_text('#include "MyGUI_Gui.h"\nmIsInitialise = true;\nBackwardCompatibility::shutdown();')
        for unit, body in (
            ('RenderItem', 'item.first->doRender();'),
            ('WidgetInput', '#include "MyGUI_Widget.h"\nonMouseMove(_left, _top);\n'
                            'onMouseButtonPressed(_left, _top, _id);\n'
                            'onMouseButtonReleased(_left, _top, _id);\n'
                            'eventMouseMove(static_cast<Widget*>(this), _left, _top);'),
            ('TextureUtility', 'uint32 toNativeColour(const Colour& _colour, VertexColourType _format)\n\t{'),
            ('ResourceManualFont', 'const GlyphInfo* ResourceManualFont::getGlyphInfo(Char _id) const\n\t{'),
            ('ResourceTrueTypeFont', 'const GlyphInfo* ResourceTrueTypeFont::getGlyphInfo(Char _id) const\n\t{\n' * 2),
        ):
            path = self.source.with_name(f'MyGUI_{unit}.cpp')
            path.write_text(f'#include "MyGUI_{unit}.h"\n{body}')

    def test_build_only(self):
        def files(folder):
            return {p.name: p.read_bytes() for p in folder.iterdir()}

        originals = files(self.source.parent)
        generate(self.source, self.output)
        generated = files(self.output.parent)
        generate(self.source, self.output)
        self.assertEqual(originals, files(self.source.parent))
        self.assertEqual(generated, files(self.output.parent))
        self.assertEqual(originals.keys(), generated.keys())
        events = generated['MyGUI_WidgetInput.cpp']
        self.assertEqual(events.count(b'omwse::historyMouseY('), 3)
        self.assertIn(b'eventMouseMove(static_cast<Widget*>(this), _left, _top);', events)
        self.assertIn(b'omwse::start();', generated[self.output.name])
        draw = generated['MyGUI_RenderItem.cpp'].decode().splitlines()
        self.assertEqual([line.strip() for line in draw[-3:]], [
            'omwse::inkBegin(item.first);',
            'item.first->doRender();',
            'omwse::inkEnd(buffer, mLastVertexCount, _target->getInfo());',
        ])
        self.assertEqual(generated['MyGUI_TextureUtility.cpp'].count(b'omwse::inkRun();'), 1)
        for font, count in (('Manual', 1), ('TrueType', 2)):
            call = b'omwse::inkGlyph(static_cast<unsigned int>(_id));'
            self.assertEqual(generated[f'MyGUI_Resource{font}Font.cpp'].count(call), count)

    def test_reject_in_place_and_drift(self):
        with self.assertRaises(ValueError):
            generate(self.source, self.source)
        renderer = self.source.with_name('MyGUI_RenderItem.cpp')
        renderer.write_text(renderer.read_text() * 2)
        with self.assertRaises(ValueError):
            generate(self.source, self.output)
        self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
