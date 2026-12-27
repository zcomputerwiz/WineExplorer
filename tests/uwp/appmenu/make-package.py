# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""make-package.py EXE VERSION OUT [ARCHITECTURE | framework]: a package with four applications for test-appmenu.sh, or a framework.

One    pictures without a plate (red), with one (white) and a tile, so the red one has to be taken
Two    only a tile (44 pixels, a green square on nothing), on the color #0000ff, so no icon of 48; the same name as One
Three  a name that is no file name and has characters that are not seen ("A B c" is left of it), and no picture
Four   not to be listed
"""
import struct
import sys
import zipfile
import zlib


def png(size, color, hole=False):
    """size x size pixels of one color; hole: only the middle half, the rest is transparent"""
    rows = b''
    for y in range(size):
        rows += b'\0'
        for x in range(size):
            inside = not hole or (size // 4 <= x < size - size // 4 and size // 4 <= y < size - size // 4)
            rows += bytes(color) + b'\xff' if inside else b'\0\0\0\0'

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def app(name, title, logo, color, extra=''):
    return f'''<Application Id="{name}" Executable="app.exe" EntryPoint="Windows.FullTrustApplication">
<uap:VisualElements DisplayName="{title}" Description="test" BackgroundColor="{color}" Square150x150Logo="Assets\\{logo}"
 Square44x44Logo="Assets\\{logo}"{extra}/></Application>
'''


exe, version, out = sys.argv[1:4]
architecture = sys.argv[4] if len(sys.argv) > 4 else 'x64'
one = 'Menu Test' if version == '1' else 'New Name'
# written as characters: Wine's xmllite cuts a reference like &#xE0041; to 16 bits (BXAML-136)
unseen = '\u00a0A/B:\u2003 \u202ec\u3164?.\U000e0041\u3000'
manifest = f'''<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
 xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
 xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities">
<Identity Name="WexTest.Menu" Publisher="CN=WineExplorer Test" Version="{version}.0.0.0" ProcessorArchitecture="{architecture}"/>
<Properties><DisplayName>Menu test package</DisplayName><PublisherDisplayName>WineExplorer</PublisherDisplayName><Logo>Assets\\One.png</Logo></Properties>
<Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.22621.0"/></Dependencies>
<Resources><Resource Language="en-US"/></Resources>
<Applications>
{app('One', one, 'One.png', 'transparent')}{app('Two', 'Menu Test', 'Two.png', '#0000ff')}{app('Three', unseen, 'Three.png', '#ffffff')}{app('Four', 'Hidden', 'One.png', '#ffffff', ' AppListEntry="none"')}</Applications>
<Capabilities><rescap:Capability Name="runFullTrust"/></Capabilities>
</Package>
'''
red, white, green, blue = (255, 0, 0), (255, 255, 255), (0, 255, 0), (0, 0, 255)
files = {
    'AppxManifest.xml': manifest.encode(),
    '%5BContent_Types%5D.xml': b'<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>',
    'app.exe': open(exe, 'rb').read(),
    'Assets/One.targetsize-24_altform-unplated.png': png(24, red),
    'Assets/One.targetsize-48_altform-unplated.png': png(48, red),
    'Assets/One.targetsize-16.png': png(16, white),
    'Assets/One.targetsize-32_contrast-black.png': png(32, blue),
    'Assets/One.scale-100.png': png(44, white),
    'Assets/OneWide.scale-400.png': png(176, blue),
    'Assets/Two.scale-100.png': png(44, green, True),
    'Assets/Two.scale-200_contrast-white.png': png(88, white),
}
if architecture == 'framework':
    files = {'AppxManifest.xml': f'''<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10">
<Identity Name="WexTest.Frame" Publisher="CN=WineExplorer Test" Version="{version}.0.0.0" ProcessorArchitecture="x64"/>
<Properties><Framework>true</Framework><DisplayName>Test framework</DisplayName><PublisherDisplayName>WineExplorer</PublisherDisplayName><Logo>One.png</Logo></Properties>
<Resources><Resource Language="en-US"/></Resources>
</Package>
'''.encode(), 'One.png': png(44, white)}
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as package:
    for name in sorted(files):
        package.writestr(name, files[name])
