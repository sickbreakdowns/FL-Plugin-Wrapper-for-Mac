#!/bin/bash
# Uebersetzt die Plugins und erzeugt FL-Plugin-Wrapper-for-Mac-<Version>.pkg im Projektordner
set -e
cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/^project(FLPluginWrapper VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
ARCH=$(uname -m)
ID=io.github.fl-plugin-wrapper # nicht aendern, daran erkennt macOS vorhandene Versionen
NAME="FL Plugin Wrapper for Mac"
echo "1/3  Building the plugins, this takes a while ..."
# Wurde der Projektordner verschoben oder umbenannt, passt der alte build-Ordner nicht mehr
if [ -f build/CMakeCache.txt ] && ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$PWD" build/CMakeCache.txt; then rm -rf ./build; fi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j 8

echo "2/3  Packing ..."
WORK=$(mktemp -d)
mkdir -p "$WORK/pkg" "$WORK/scripts"
GROUPS_XML=""; CHOICES=""; REFS=""
text() { printf '%s' "$1" | sed 's/&/\&amp;/g; s/</\&lt;/g; s/"/\&quot;/g'; }
pack() { # Ordner, Kennung, Name des Plugins
    local root="$WORK/root-$1"
    mkdir -p "$root"
    cp -R "build/$1_artefacts/Release/AU/$3.component" "$root/"
    strip -x "$root/$3.component/Contents/MacOS/"* 2>/dev/null || true
    codesign --force --deep -s - "$root/$3.component" 2>/dev/null
    # Sonst sucht macOS nach einer vorhandenen Kopie und installiert dorthin, z. B. in den build-Ordner
    cat > "$WORK/$1.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><array><dict>
<key>RootRelativeBundlePath</key><string>$(text "$3").component</string>
<key>BundleIsRelocatable</key><false/>
<key>BundleIsVersionChecked</key><false/>
<key>BundleHasStrictIdentifier</key><false/>
<key>BundleOverwriteAction</key><string>upgrade</string>
</dict></array></plist>
PLIST
    pkgbuild --quiet --root "$root" --component-plist "$WORK/$1.plist" --identifier "$2" --version "$VERSION" \
             --install-location "/Library/Audio/Plug-Ins/Components" "$WORK/pkg/$1.pkg"
}
group() { # Kennung, Titel, Beschreibung. Alphabetisch, experimentelle Plugins sind nicht vorausgewaehlt
    local lines="" selected enabled about
    while IFS='|' read -r target name folder code maker effect gate kind sidechain; do
        selected=true; enabled=true
        about="Uses $folder from your own FL Studio installation."
        [ "$sidechain" = 1 ] && about="$about Has a sidechain input."
        case "$kind" in
            bridge) selected="hasFL()"; enabled="hasFL()"
                    about="Loads FL Studio in the background. Requires the FL Studio Audio Unit." ;;
            experimental) selected=false
                    about="Starts, but stayed silent in our test or does little outside FL Studio." ;;
        esac
        pack "$target" "$ID.$target" "$name"
        lines="$lines            <line choice=\"$target\"/>
"
        CHOICES="$CHOICES    <choice id=\"$target\" title=\"$(text "$name")\" start_selected=\"$selected\" enabled=\"$enabled\" description=\"$(text "$about")\"><pkg-ref id=\"$ID.$target\"/></choice>
"
        REFS="$REFS    <pkg-ref id=\"$ID.$target\" version=\"$VERSION\">$target.pkg</pkg-ref>
"
    done < <(grep '^[^#]' plugins.txt | awk -F'|' -v g="$1" '($8 == "experimental" ? "experimental" : $6 == 1 ? "effects" : "instruments") == g' | LC_ALL=C sort -f -t'|' -k2,2)
    GROUPS_XML="$GROUPS_XML        <line choice=\"group-$1\">
$lines        </line>
"
    CHOICES="$CHOICES    <choice id=\"group-$1\" title=\"$2\" description=\"$3\"/>
"
}
group instruments  "Instruments"  "FL Studio instruments as separate Audio Unit (AU) plugins."
group effects      "Effects"      "FL Studio effects as separate Audio Unit (AU) plugins."
group experimental "Experimental" "These start, but stayed silent in our test or do little outside FL Studio."

# Letzter Schritt, immer dabei: Presets und Startzustand
cp installer/scripts/postinstall installer/scripts/setup.pl plugins.txt "$WORK/scripts/"
chmod 755 "$WORK/scripts/postinstall"
pkgbuild --quiet --nopayload --scripts "$WORK/scripts" --identifier "$ID.setup" --version "$VERSION" "$WORK/pkg/setup.pkg"

cat > "$WORK/distribution.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>$NAME $VERSION</title>
    <welcome file="welcome.html" mime-type="text/html"/>
    <conclusion file="conclusion.html" mime-type="text/html"/>
    <options customize="always" require-scripts="false" hostArchitectures="$ARCH"/>
    <domains enable_anywhere="false" enable_currentUserHome="true" enable_localSystem="false"/>
    <volume-check><allowed-os-versions><os-version min="11.0"/></allowed-os-versions></volume-check>
    <script>
function hasFL() { return system.files.fileExistsAtPath('/Library/Audio/Plug-Ins/Components/FL Studio.component'); }
    </script>
    <choices-outline>
$GROUPS_XML        <line choice="setup"/>
    </choices-outline>
$CHOICES    <choice id="setup" title="Setup" visible="false" start_selected="true"><pkg-ref id="$ID.setup"/></choice>
$REFS    <pkg-ref id="$ID.setup" version="$VERSION">setup.pkg</pkg-ref>
    <pkg-ref id="$ID.setup"><must-close><app id="com.apple.logic10"/><app id="com.apple.garageband10"/><app id="com.ableton.live"/><app id="com.cockos.reaper"/></must-close></pkg-ref>
</installer-gui-script>
XML

echo "3/3  Creating the installer ..."
OUT="$PWD/${NAME// /-}-$VERSION.pkg"
productbuild --quiet --distribution "$WORK/distribution.xml" --package-path "$WORK/pkg" --resources installer/resources "$WORK/fertig.pkg"
/usr/bin/perl installer/anonym.pl "$WORK/fertig.pkg" "$WORK/anonym.pkg"
mv -f "$WORK/anonym.pkg" "$OUT"
printf '%s' "$OUT" > build/paket.txt
rm -rf "${WORK:?}"
echo "$OUT ($(du -h "$OUT" | cut -f1 | tr -d ' '))"
