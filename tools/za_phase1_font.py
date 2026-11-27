#!/usr/bin/env python3
"""Build locally installed open-source Noto SC glyphs into an ImGui header.
No font is included in the source patch. Font data is generated on the runner.
"""
from pathlib import Path
import re, subprocess, tempfile
from fontTools.ttLib import TTFont
from fontTools import subset
root=Path(__file__).resolve().parent.parent
fontpath=Path('/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc')
imgui=(root/'lib/imgui/imgui_draw.cpp').read_text()
common=imgui.split('ImFontAtlas::GetGlyphRangesChineseSimplifiedCommon()',1)[1].split('accumulative_offsets_from_0x4E00[]',1)[1].split('{',1)[1].split('}',1)[0]
common=re.sub(r'//[^\n]*','',common)
cps=set(range(32,127))|set(range(0x3000,0x3100))|set(range(0xff00,0xfff0))
cp=0x4e00
for n in re.findall(r'\b\d+\b',common):
    cp+=int(n); cps.add(cp)
for p in (root/'src/pokemon_za/mod_debug_tools/src').glob('bag_browser*.h'):
    cps.update(ord(c) for c in p.read_text() if ord(c)>127 and ord(c)<=0xffff)
cps.add(ord('师'))
f=TTFont(fontpath,fontNumber=2)
assert 'SC' in f['name'].getDebugName(1), 'Wrong TTC face'
cmap=f.getBestCmap(); cps &= cmap.keys()
assert set(map(ord,'大师球背包加载物品')) <= cps
opts=subset.Options();opts.layout_features=[];opts.layout_closure=False;opts.hinting=False
sub=subset.Subsetter(options=opts);sub.populate(unicodes=cps);sub.subset(f)
with tempfile.TemporaryDirectory() as d:
    p=Path(d); otf=p/'noto_sc.otf'; f.save(otf)
    subprocess.run(['clang++','-O2',str(root/'lib/imgui/misc/fonts/binary_to_compressed_c.cpp'),'-o',str(p/'compress')],check=True)
    data=subprocess.check_output([str(p/'compress'),'-u8',str(otf),'za_sc'],text=True)
    ranges=','.join(f'0x{x:x},0x{x:x}' for x in sorted(cps))
    (root/'src/common/src/fonts/za_simplified_cn.h').write_text(data+'\nstatic const ImWchar za_sc_glyph_ranges[]={'+ranges+',0};\n')
print(f'Generated SC font coverage: {len(cps)} glyphs')
