"""Writes Resources/licenses/third-party-*.txt and each product's .jucer "licenses" group:
the notices each app shows under About > Third-party licenses. Rerun after updating JUCE
or a dependency (JUCE_MODULES overrides ~/JUCE/modules), then check the versions below."""
import os, re, hashlib
from pathlib import Path
R = Path(__file__).resolve().parent.parent; J = Path(os.environ.get('JUCE_MODULES', Path.home() / 'JUCE/modules'))
C = R / 'modules/osci_gui/third_party/chowdsp_utils/modules'
OUT = R / 'Resources/licenses'
ALL = ('osci-render', 'sosci', 'osci-motion'); RM = ('osci-render', 'osci-motion'); RS = ('osci-render', 'sosci')


def file_element(fid, fn):
    """A FILE element wrapped as Projucer writes it, so resaving changes nothing:
    a new line starts once the attributes on a line pass 60 characters."""
    out, line = '        <FILE', 0
    for name, value in (('id', fid), ('name', fn), ('compile', '0'), ('resource', '1'), ('file', f'Resources/licenses/{fn}')):
        if line > 60:
            out += '\n' + ' ' * 13
            line = 0
        att = f' {name}="{value}"'
        out += att
        line += len(att)
    return out + '/>\n'

def f(p): return Path(p).read_text(errors='replace')
def lines(p, a, b): return '\n'.join(f(p).split('\n')[a - 1:b])
def comment(p, a, b):  # strip // or leading comment decoration
    out = []
    for l in lines(p, a, b).split('\n'):
        l = re.sub(r'^\s*(//|/\*=*|\*/|=+\*/)\s?', '', l)
        out.append(l.strip())
    return '\n'.join(out).strip('\n')
def section(p, start, end=None):
    t = f(p); i = t.index(start); j = t.index(end, i + len(start)) if end else len(t)
    return t[i + len(start):j].strip('\n')

BSD3 = """Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."""
MIT = section(R / 'modules/osci_gui/THIRD_PARTY_NOTICES.md', 'Copyright (c) Neil Thapen\n', '## SwitchButton')
APACHE_REF = 'Licensed under the Apache License, Version 2.0, whose full text is at the end of this list.'
AGPL_REF = 'Licensed under the GNU Affero General Public License, Version 3, whose full text is at the end of this list.'

# id: (name, version, license, url, products, platform, text)
E = {
 'harfbuzz': ('HarfBuzz', '15.0.0', 'MIT', 'https://harfbuzz.github.io', ALL, None, f(J / 'juce_graphics/fonts/harfbuzz/COPYING')),
 'juce': ('JUCE', '9.0.7', 'AGPL-3.0', 'https://juce.com', ALL, None, 'Copyright (c) Raw Material Software Limited\n\n' + AGPL_REF),
 'sheenbidi': ('SheenBidi', '2.9.0', 'Apache-2.0', 'https://github.com/Tehreer/SheenBidi', ALL, None, 'Copyright (C) Muhammad Tayyab Akram.\n\n' + APACHE_REF),
 'lunasvg': ('LunaSVG', '3.5.0', 'MIT', 'https://github.com/sammycage/lunasvg', ALL, None, f(J / 'juce_graphics/drawables/lunasvg/LICENSE')),
 'plutovg': ('PlutoVG', '1.3.2', 'MIT', 'https://github.com/sammycage/plutovg', ALL, None, f(J / 'juce_graphics/drawables/lunasvg/plutovg/LICENSE')),
 'ijg-jpeg': ('Independent JPEG Group', '10', 'IJG', 'https://ijg.org', ALL, None, 'This software is based in part on the work of the Independent JPEG Group.\n\n' + lines(J / 'juce_graphics/image_formats/jpglib/README', 114, 145)),
 'libwebp': ('libwebp', '1.6.0', 'BSD-3-Clause', 'https://chromium.googlesource.com/webm/libwebp', ALL, None, f(J / 'juce_graphics/image_formats/libwebp/COPYING')),
 'flac': ('FLAC', '1.5.0', 'BSD-3-Clause', 'https://xiph.org/flac', ALL, None, f(J / 'juce_audio_formats/codecs/flac/Flac Licence.txt')),
 'libogg': ('libogg', '1.3.6', 'BSD-3-Clause', 'https://xiph.org/ogg', ALL, None, f(J / 'juce_audio_formats/codecs/ogg/COPYING')),
 'libvorbis': ('libvorbis', '1.3.7', 'BSD-3-Clause', 'https://xiph.org/vorbis', ALL, None, f(J / 'juce_audio_formats/codecs/vorbis/COPYING')),
 'opus': ('Opus', '1.6.1', 'BSD-3-Clause', 'https://opus-codec.org', ALL, None, f(J / 'juce_audio_formats/codecs/opus/opus/COPYING')),
 'opusfile': ('opusfile', '0.12', 'BSD-3-Clause', 'https://opus-codec.org', ALL, None, f(J / 'juce_audio_formats/codecs/opus/opusfile/COPYING')),
 'libopusenc': ('libopusenc', '0.3', 'BSD-3-Clause', 'https://opus-codec.org', ALL, None, f(J / 'juce_audio_formats/codecs/opus/libopusenc/COPYING')),
 'chromium-cubic-bezier': ('Chromium cubic bezier', '', 'BSD-3-Clause', 'https://chromium.googlesource.com/chromium/src', ALL, None, 'Copyright 2014 The Chromium Authors\n\n' + BSD3),
 'vst3-sdk': ('VST 3 SDK', '3.8.0', 'MIT', 'https://github.com/steinbergmedia/vst3sdk', RS, None, f(J / 'juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt')),
 'audiounitsdk': ('AudioUnitSDK', '1.1.0', 'Apache-2.0', 'https://github.com/apple/AudioUnitSDK', RS, 'macOS', 'Copyright (c) Apple Inc.\n\n' + APACHE_REF),
 'thorvg': ('ThorVG', '1.0.0', 'MIT', 'https://github.com/thorvg/thorvg', RM, None, f(R / 'modules/thorvg/LICENSE')),
 'rapidjson': ('RapidJSON', '', 'MIT', 'https://rapidjson.org', RM, None, f(R / 'modules/thorvg/src/loaders/lottie/rapidjson/LICENSE')),
 'luajit': ('LuaJIT', '2.1', 'MIT', 'https://luajit.org', RM, None, f(R / 'modules/osci_scripting/third_party/LuaJIT/COPYRIGHT')),
 'melatonin-blur': ('melatonin_blur', '1.4.0', 'MIT', 'https://github.com/sudara/melatonin_blur', ALL, None, f(R / 'modules/melatonin_blur/LICENSE')),
 'gin-blur': ('Gin', '', 'BSD-3-Clause', 'https://github.com/FigBug/Gin', ALL, None, comment(R / 'modules/melatonin_blur/melatonin/implementations/gin.h', 3, 30)),
 'chowdsp-utils': ('chowdsp_utils', '2.3.0', 'BSD-3-Clause, GPL-3.0', 'https://github.com/Chowdhury-DSP/chowdsp_utils', ALL, None,
    'Copyright (c) Jatin Chowdhury\n\nchowdsp_dsp_data_structures, chowdsp_dsp_utils and chowdsp_filters are licensed under the GNU General Public License v3. The other modules are licensed as follows:\n\n' + BSD3),
 'types-list': ('types_list', '', 'MIT', 'https://github.com/jatinchowdhury18/types_list', ALL, None, f(C / 'common/chowdsp_core/third_party/types_list/LICENSE')),
 'short-alloc': ('short_alloc', '', 'MIT', 'https://howardhinnant.github.io/stack_alloc.html', ALL, None, comment(C / 'common/chowdsp_data_structures/third_party/short_alloc.h', 4, 24)),
 'xsimd': ('xsimd', '', 'BSD-3-Clause', 'https://github.com/xtensor-stack/xsimd', ALL, None, f(C / 'dsp/chowdsp_simd/third_party/xsimd/LICENSE')),
 'gcem': ('GCE-Math', '', 'Apache-2.0', 'https://github.com/kthohr/gcem', ALL, None, f(C / 'dsp/chowdsp_math/third_party/gcem/NOTICE.txt') + '\n\n' + APACHE_REF),
 'moodycamel': ('moodycamel ReaderWriterQueue', '', 'BSD-2-Clause', 'https://github.com/cameron314/readerwriterqueue', ALL, None, f(C / 'dsp/chowdsp_dsp_data_structures/third_party/moodycamel/LICENSE.md')),
 'xxy-oscilloscope': ('XXY Oscilloscope', '', 'MIT', 'https://dood.al/oscilloscope', ALL, None, 'The oscilloscope renderer is based on Neil Thapen\'s XXY Oscilloscope.\n\nCopyright (c) Neil Thapen\n\n' + MIT),
 'jux-switchbutton': ('JUX SwitchButton', '', 'MIT', 'https://github.com/talaviram/JUX', ALL, None, comment(R / 'modules/osci_gui/components/osci_SwitchButton.h', 4, 24)),
 'tinyobjloader': ('tinyobjloader', '2.0.0rc13', 'MIT', 'https://github.com/tinyobjloader/tinyobjloader', ALL, None, lines(R / 'modules/osci_file_import/third_party/tinyobjloader/LICENSE', 1, 21)),
 'chinese-postman': ('Chinese Postman', '', 'MIT', 'https://github.com/dilsonpereira/Minimum-Cost-Perfect-Matching', ALL, None, f(R / 'modules/osci_file_import/third_party/chinese_postman/LICENSE')),
 'fira-sans': ('Fira Sans', '', 'OFL-1.1', 'https://github.com/mozilla/Fira', ALL, None, f(R / 'Resources/fonts/OFL.txt')),
 'material-design-icons': ('Material Design Icons', '', 'Apache-2.0', 'https://pictogrammers.com/library/mdi', ALL, None, 'Icons by Pictogrammers.\n\n' + APACHE_REF),
 'material-symbols': ('Material Symbols', '', 'Apache-2.0', 'https://github.com/google/material-design-icons', ALL, None, 'Icons by Google.\n\n' + APACHE_REF),
 'lottie-samples': ('Lottie sample animations', '', 'Apache-2.0, MIT', 'https://github.com/airbnb', RM, None,
    'Copyright (c) Airbnb, Inc.\n\nandroid_wave, lottie_logo_1 and lottie_logo_2 come from lottie-android (https://github.com/airbnb/lottie-android). ' + APACHE_REF
    + '\n\nswitch, heart and pin_jump come from lottie-ios (https://github.com/airbnb/lottie-ios) and are licensed under the MIT License:\n\nCopyright (c) Airbnb, Inc.\n\n' + MIT),
 'lottiefiles': ('LottieFiles animations', '', 'Lottie Simple License', 'https://lottiefiles.com/page/license', RM, None,
    'These example animations are used under the Lottie Simple License (https://lottiefiles.com/page/license):\n\n'
    '"Hello (apple)" by Noé M\n"Blinking Eye" by Bhargav Savaliya\n"Loading" by Animations by A.Basit\n"Material wave loading" by LottieFiles\n"Cat Movement" by Abdul Latif\n"Dice roll" by Vladyslav Oliinyk'),
 'syphon': ('Syphon', '5', 'BSD-3-Clause', 'https://github.com/Syphon/Syphon-Framework', ALL, 'macOS', section(R / 'modules/osci_texture_interop/THIRD_PARTY_NOTICES.md', '## Syphon Framework License\n', '## Spout2 License')),
 'spout2': ('Spout2', '2.007.017', 'BSD-2-Clause', 'https://github.com/leadedge/Spout2/releases/tag/2.007.017', ALL, 'Windows',
    'SpoutLibrary.dll is the unchanged file from the Spout-SDK-binaries_2-007-017_1.zip release (SHA-256 31f12268169397bacd9048903d9ad711fae58b788e90a860598b21b1daae62eb).\n\n' + section(R / 'modules/osci_texture_interop/THIRD_PARTY_NOTICES.md', '## Spout2 License\n').replace('BSD 2-Clause License\n\n', '')),
}
def terms(text):  # the license itself, without the appendix on applying it to your own work
    return text[:text.index('END OF TERMS AND CONDITIONS') + len('END OF TERMS AND CONDITIONS')]
def unmarkdown(text):
    text = re.sub(r'^#+ ', '', text, flags=re.M)
    text = re.sub(r'^-   ', '\n', text, flags=re.M)
    return re.sub(r'<(https?://[^>]+)>', r'\1', text)
# Texts several components share, shown once at the end: (name, SPDX id of the users, text).
TEXTS = {
    'apache-2.0': ('Apache License 2.0', 'Apache-2.0', terms(f(J / 'juce_graphics/unicode/sheenbidi/LICENSE'))),
    'agpl-3.0': ('GNU Affero General Public License v3', 'AGPL-3.0', unmarkdown(terms(f(J / 'juce_gui_extra/native/typescript/webview-interop/LICENSE-AGPL.md')))),
}

for old in OUT.glob('third-party-*.txt'):
    old.unlink()
OUT.mkdir(exist_ok=True)
per = {p: [] for p in ALL}
for key, (name, version, lic, url, products, platform, text) in E.items():
    head = [f'Name: {name}', f'License: {lic}']
    if version: head.append(f'Version: {version}')
    if url: head.append(f'URL: {url}')
    if platform: head.append(f'Platform: {platform}')
    fn = f'third-party-{key}.txt'
    (OUT / fn).write_text('\n'.join(head) + '\n\n' + text.strip() + '\n')
    for p in products: per[p].append(fn)
for key, (name, spdx, text) in TEXTS.items():
    fn = f'third-party-text-{key}.txt'
    (OUT / fn).write_text(f'Name: {name}\nKind: text\n\n' + text.strip() + '\n')
    users = {p for e in E.values() if e[2] == spdx for p in e[4]}
    for p in users: per[p].append(fn)

jucers = {'osci-render': 'osci-render.jucer', 'sosci': 'sosci.jucer', 'osci-motion': 'osci-motion.jucer'}
gid = {'osci-render': '{6B1D2C3E-4F50-4A61-8B72-9C83D4E5F601}', 'sosci': '{6B1D2C3E-4F50-4A61-8B72-9C83D4E5F602}', 'osci-motion': '{6B1D2C3E-4F50-4A61-8B72-9C83D4E5F603}'}
for product, files in per.items():
    p = R / jucers[product]; s = p.read_text()
    s = re.sub(r'      <GROUP id="[^"]*" name="licenses">.*?</GROUP>\n', '', s, flags=re.S)
    entries = ''.join(file_element(hashlib.md5((product + fn).encode()).hexdigest()[:6], fn) for fn in sorted(files))
    m = re.search(r'      <GROUP id="[^"]*" name="fonts">.*?      </GROUP>\n', s, flags=re.S)
    s = s[:m.end()] + f'      <GROUP id="{gid[product]}" name="licenses">\n{entries}      </GROUP>\n' + s[m.end():]
    p.write_text(s)
    print(product, len(files))
