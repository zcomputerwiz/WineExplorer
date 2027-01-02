#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The file types and protocols of a package in its catalog record (docs/uwp/DESIGN_FILE_ACTIVATION.md and
# DESIGN_PROTOCOL_ACTIVATION.md, part 1), on a WoW64 Wine build: wexappx writes an "x-filetype" line for each type and an
# "x-protocol" line for each protocol an application may take, leaves the others out with a word and
# installs the package all the same; a record with a bad line is corrupt for the server, which then starts nothing.
#
#   run-filetypes.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist. The application is the activation test's (../activation/acttest.c). Prints PASS/FAIL lines;
# overall=0 when everything passed.
# A screen of its own, never the one of the shell that starts this: all WSL distributions see each other's X servers, and a
# window of this test in the middle of another test's screen makes that one fail.
if [ -z "${WEX_OWN_DISPLAY:-}" ]; then
  exec env -u WAYLAND_DISPLAY WEX_OWN_DISPLAY=1 xvfb-run -a -s '-screen 0 1280x800x24' bash "$0" "$@"
fi
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -p -- "$run/pkg"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
w() { local log=$1; shift; timeout --kill-after=10s 300s "$build/wine" "$@" > "$log" 2>&1; }

x86_64-w64-mingw32-gcc -O1 -municode -D_WIN32_WINNT=0x0A00 -o "$run/pkg/acttest.exe" "$here/../activation/acttest.c" \
  -lole32 -luuid -ladvapi32 || { note "FAIL build"; exit 1; }
w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/wexappx.exe"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

long=$(printf 'x%.0s' $(seq 1 70))
types=".wextest .WexOther .bat .Exe .two.dots .no|bar .$long dotless .größe .WEXTEST .c++ .7z"
filetypes=$(for t in $types; do printf '<uap:FileType>%s</uap:FileType>' "$t"; done)
long_protocol=$(printf 'x%.0s' $(seq 1 40))
long_name=$(printf 'x%.0s' $(seq 1 300))
protocols=""
for p in wex-one wex.two+3 file exefile Upper 9digit x "with space" "$long_protocol" "$long_name" wex-one; do
  protocols="$protocols<uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"$p\"><uap:DisplayName>A link</uap:DisplayName></uap:Protocol></uap:Extension>"
done
cat > "$run/pkg/AppxManifest.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10" xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10" IgnorableNamespaces="uap">
  <Identity Name="WineExplorer.FileTypes" Publisher="CN=WineExplorer File Types" Version="1.0.0.0" ProcessorArchitecture="x64" />
  <Properties><DisplayName>File types</DisplayName><PublisherDisplayName>WineExplorer</PublisherDisplayName><Logo>logo.png</Logo></Properties>
  <Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.26100.0" /></Dependencies>
  <Resources><Resource Language="en-us" /></Resources>
  <Applications>
    <Application Id="App" Executable="acttest.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="App" Description="App" BackgroundColor="transparent" Square150x150Logo="logo.png" Square44x44Logo="logo.png" />
      <Extensions>
        <uap:Extension Category="windows.fileTypeAssociation">
          <uap:FileTypeAssociation Name="first"><uap:DisplayName>.notatype</uap:DisplayName><uap:SupportedFileTypes>$filetypes</uap:SupportedFileTypes></uap:FileTypeAssociation>
        </uap:Extension>
        <uap:Extension Category="windows.fileTypeAssociation">
          <uap:FileTypeAssociation Name="any"><uap:SupportedFileTypes><uap:FileType ContentType="text/x-wex">.second</uap:FileType><uap:SupportsAnyFileType /></uap:SupportedFileTypes></uap:FileTypeAssociation>
        </uap:Extension>
        $protocols
      </Extensions>
    </Application>
    <Application Id="Other" Executable="acttest.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="Other" Description="Other" BackgroundColor="transparent" Square150x150Logo="logo.png" Square44x44Logo="logo.png" />
      <Extensions>
        <uap:Extension Category="windows.fileTypeAssociation">
          <uap:FileTypeAssociation Name="first"><uap:SupportedFileTypes><uap:FileType>.wextest</uap:FileType></uap:SupportedFileTypes></uap:FileTypeAssociation>
        </uap:Extension>
        <uap:Extension Category="windows.protocol"><uap:Protocol Name="wex-one" /></uap:Extension>
      </Extensions>
    </Application>
  </Applications>
</Package>
EOF
printf 'logo' > "$run/pkg/logo.png"
printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$run/pkg/[Content_Types].xml"
(cd "$run/pkg" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/filetypes.appx")

w "$run/install.log" wexappx install --development "Z:$run/filetypes.appx"; check $? "the package is installed, unusual types and all"
full=$(tr -d '\r' < "$run/install.log" | sed -n 's/^Installed //p')
family=$(tr -d '\r' < "$run/install.log" | sed -n 's/^Application: \(.*\)!.*$/\1/p' | head -1)
record="$WINEPREFIX/appx-catalog/$full.wexappx"
# the record is UTF-16
iconv -f UTF-16LE -t UTF-8 "$record" | sed 's/^\xef\xbb\xbf//' | grep '^x-filetype' > "$run/types.txt"
printf 'x-filetype\t%s\n' $'App\tfirst\t.wextest' $'App\tfirst\t.WexOther' $'App\tfirst\t.c++' $'App\tfirst\t.7z' $'App\tany\t.second' \
  $'Other\tfirst\t.wextest' > "$run/expected.txt"
cmp -s "$run/types.txt" "$run/expected.txt"; check $? "the record has the types the applications may take, each once"
diff "$run/expected.txt" "$run/types.txt" | sed 's/^/  /'
iconv -f UTF-16LE -t UTF-8 "$record" | grep '^x-protocol' > "$run/protocols.txt"
printf 'x-protocol\t%s\n' $'App\twex-one' $'App\twex.two+3' $'Other\twex-one' > "$run/expected-protocols.txt"
cmp -s "$run/protocols.txt" "$run/expected-protocols.txt"; check $? "the record has the protocols the applications may take, each once"
diff "$run/expected-protocols.txt" "$run/protocols.txt" | sed 's/^/  /'
left=$(tr -d '\r' < "$run/install.log" | grep -a '^Protocol' | grep -ac 'left out')
[ "$left" = 8 ]; check $? "the other protocols are named as left out ($left of 8)"
[ "$(tr -d '\r' < "$run/install.log" | grep -acE '^Protocol (file|exefile) .*no application may take it')" = 2 ]; check $? "protocols of the system are named as forbidden"
left=$(tr -d '\r' < "$run/install.log" | grep -a '^File type' | grep -ac 'left out')
[ "$left" = 7 ]; check $? "the others are named as left out ($left of 7)"
[ "$(tr -d '\r' < "$run/install.log" | grep -a 'left out: no application may take it' | grep -aicE '\.(bat|exe) ')" = 2 ]; check $? "programs are named as forbidden"
[ "$(tr -d '\r' < "$run/install.log" | grep -ac 'App opens any file type: not supported yet')" = 1 ]; check $? "an application for any type says so, once"

# 0 when the application started and wrote its file
starts() {
  local dir="act-$1"
  mkdir -p "$WINEPREFIX/drive_c/$dir"
  w "$run/$1.log" "$run/pkg/acttest.exe" main "$family" "C:\\$dir"
  [ -s "$WINEPREFIX/drive_c/$dir/from-ordinary.txt" ]
}
starts good; check $? "the server reads the record: the application starts"
cp "$record" "$run/record.good"
append() { { cat "$run/record.good"; printf '%s\n' "$1" | iconv -f UTF-8 -t UTF-16LE; } > "$record"; }
n=0
for line in $'x-filetype\tApp\tfirst\t.two.dots' $'x-filetype\tApp\tfirst\tdotless' $'x-filetype\tApp\tfirst' $'x-filetype\tNobody\tfirst\t.x' \
  $'x-filetype\tApp\tfirst\t.WEXTEST' $'x-filetype\tApp\tbad name\t.x' $'x-protocol\tApp\tUpper' $'x-protocol\tApp\tx' $'x-protocol\tApp' \
  $'x-protocol\tApp\twex-one' $'x-protocol\tNobody\twex-new' $'x-protocol\tApp\twex-new\tmore' $'x-protocol\tApp\twex:new'; do
  n=$((n + 1))
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  append "$line"
  if starts "bad$n"; then check 1 "a bad line makes the record corrupt: $(printf '%s' "$line" | tr '\t' ' ')"; else check 0 "a bad line makes the record corrupt: $(printf '%s' "$line" | tr '\t' ' ')"; fi
done
"$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
append $'x-later\tanything'
starts later; check $? "a line of a later version is passed over"
"$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
append $'x-filetype\tApp\tfirst\t.more\nx-protocol\tApp\twex-more'
starts more; check $? "good lines that are added this way are read: the bad ones are refused for what they say"
"$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
append $'x-filetype\tApp\tfirst\t.exe\nx-protocol\tApp\tfile'
starts forbidden; check $? "a type or a protocol that is forbidden today does not make the record corrupt (it is only never offered)"
cp "$run/record.good" "$record"
w "$run/uninstall.log" wexappx uninstall "$full"; check $? "uninstall"
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
