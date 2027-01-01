"""Generate build-local translation units without editing the pinned MyGUI 3.4.3 checkout."""
import argparse
from pathlib import Path


def replace(source, anchor, replacement, expected=1):
    if source.count(anchor) != expected:
        raise ValueError(f'Unexpected MyGUI 3.4.3 anchor: {anchor}')
    return source.replace(anchor, replacement)


def integrate(source):
    for anchor, replacement in (
        ('#include "MyGUI_Gui.h"', '#include "MyGUI_Gui.h"\nnamespace omwse { void start(); void stop(); }'),
        ('mIsInitialise = true;', 'mIsInitialise = true;\n\t\tomwse::start();'),
        ('BackwardCompatibility::shutdown();', 'omwse::stop();\n\t\tBackwardCompatibility::shutdown();'),
    ):
        source = replace(source, anchor, replacement)
    return source


def render(source):
    header = '#include "MyGUI_RenderItem.h"'
    source = replace(source, header, header + """
#include <cstddef>
namespace omwse
{
    void inkBegin(MyGUI::ISubWidget*) noexcept;
    void inkEnd(MyGUI::Vertex*, std::size_t, const MyGUI::RenderTargetInfo&) noexcept;
}""")
    draw = 'item.first->doRender();'
    return replace(source, draw,
                   'omwse::inkBegin(item.first);\n' + '\t' * 5 + draw + '\n' +
                   '\t' * 5 + 'omwse::inkEnd(buffer, mLastVertexCount, _target->getInfo());')


def history_input(source):
    header = '#include "MyGUI_Widget.h"'
    source = replace(source, header, header + '\nnamespace omwse { int historyMouseY(MyGUI::Widget*, int) noexcept; }')
    for method in ('onMouseMove', 'onMouseButtonPressed', 'onMouseButtonReleased'):
        # The BookPage consumes document coordinates. Other listeners keep
        # the original mouse event in viewport coordinates.
        call = method + '(_left, _top'
        source = replace(source, call, method + '(_left, omwse::historyMouseY(static_cast<Widget*>(this), _top)')
    return source


def trace_entry(source, unit, signature, declaration, call, expected=1):
    header = f'#include "MyGUI_{unit}.h"'
    source = replace(source, header, header + '\nnamespace omwse { void ' + declaration + ' noexcept; }')
    entry = signature + '\n\t{'
    return replace(source, entry, entry + '\n\t\tomwse::' + call + ';', expected)


def generate(source, output):
    if source.parent.resolve() == output.parent.resolve():
        raise ValueError('Use a separate MyGUI build directory')
    units = {output.name: integrate(source.read_text(encoding='utf-8'))}
    for unit in ('RenderItem', 'TextureUtility', 'WidgetInput', 'ResourceManualFont', 'ResourceTrueTypeFont'):
        name = f'MyGUI_{unit}.cpp'
        if name in units:
            raise ValueError('Conflicting generated file names')
        original = (source.parent / name).read_text(encoding='utf-8')
        if unit == 'RenderItem':
            units[name] = render(original)
        elif unit == 'WidgetInput':
            units[name] = history_input(original)
        elif unit == 'TextureUtility':
            units[name] = trace_entry(
                original, unit, 'uint32 toNativeColour(const Colour& _colour, VertexColourType _format)',
                'inkRun()', 'inkRun()')
        else:
            # The pinned TrueType source has both FreeType and no-FreeType branches.
            units[name] = trace_entry(
                original, unit, f'const GlyphInfo* {unit}::getGlyphInfo(Char _id) const',
                'inkGlyph(unsigned int)', 'inkGlyph(static_cast<unsigned int>(_id))',
                2 if unit == 'ResourceTrueTypeFont' else 1)

    # Validate all anchors before emitting even the first copy.
    output.parent.mkdir(exist_ok=True, parents=True)
    for name, generated in units.items():
        dest = output.parent / name
        if dest.is_symlink() or (dest.exists() and dest.stat().st_nlink > 1):
            raise ValueError('Refusing to overwrite a linked file')
        dest.write_bytes(generated.encode('utf-8'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    generate(args.source, args.output)
