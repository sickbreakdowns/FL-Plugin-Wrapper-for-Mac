#!/bin/bash
# Removes everything FL Plugin Wrapper for Mac has installed, including versions under the old name FlexWrapper.
# FL Studio itself, the FL Studio Audio Unit and presets you saved yourself are not touched.
LIB="${HOME:?}/Library"
if pgrep -xq "Logic Pro|GarageBand|Live|REAPER"; then echo "Please quit your DAW (Cmd + Q) and start again."; exit 1; fi
echo "This removes all plugins of FL Plugin Wrapper for Mac (formerly FlexWrapper), their preset links, logs and settings."
echo "FL Studio and presets you saved yourself stay."
printf "Type y and press Return to continue: "
read -r answer
case "$answer" in y|Y|j|J) ;; *) echo "Nothing was removed."; exit 0 ;; esac
echo

# 1. Plugins, recognised by their bundle identifier
count=0
for item in "$LIB/Audio/Plug-Ins/Components/"*.component; do
    [ -d "$item" ] && [ ! -L "$item" ] || continue
    if grep -qE "<string>io\.github\.(flexwrapper|fl-plugin-wrapper)\." "$item/Contents/Info.plist" 2>/dev/null; then
        rm -rf "${item:?}" && count=$((count + 1))
    fi
done
echo "Plugins removed: $count"

# 2. Preset links. Only files that point to an FL Studio preset, never your own
/usr/bin/perl - "$LIB/Audio/Presets/Image-Line" <<'PERL'
use strict; use warnings; use File::Find ();
my ($root) = @ARGV; my ($gone, $kept) = (0, 0);
if (-d $root) {
    File::Find::finddepth({ no_chdir => 1, wanted => sub {
        my $f = $_;
        if (-l $f) { return; }
        if (-d $f) {
            return if $f eq $root;
            opendir(my $d, $f) or return; my @left = grep { !/^\.\.?$/ } readdir $d; closedir $d;
            if (@left == 1 && $left[0] eq '.DS_Store') { unlink "$f/.DS_Store"; }
            rmdir $f; # klappt nur bei leeren Ordnern
        }
        elsif ($f =~ m{/\.fl-presets$}) { unlink $f; }
        elsif ($f =~ /\.aupreset$/) {
            open(my $h, '<:raw', $f) or return; local $/; my $t = <$h>; close $h;
            if (defined $t && $t =~ m{<key>jucePluginState</key>\s*<data>\s*(?:RkxYU|RlBXU)}) { $gone++ if unlink $f; } # FLXP, FPWP
            else { $kept++; }
        }
    } }, $root);
    rmdir $root;
}
print "Preset links removed: $gone\n";
print "Your own presets kept: $kept (in $root)\n" if $kept;
PERL

# 3. Settings and logs
for item in "Application Support/FL Plugin Wrapper" "Application Support/FlexWrapper" "Application Support/ToxicBridge"; do
    [ -d "$LIB/$item" ] && rm -rf "${LIB:?}/${item:?}" && echo "Removed: $item"
done
rm -f "$LIB/Logs/FL Plugin Wrapper.log" "$LIB/Logs/FL Plugin Wrapper "{Toxic,Installer,Build}.log
rm -f "$LIB/Logs/FlexWrapper.log" "$LIB/Logs/FlexWrapper-"{bauen,auval,installer}.log "$LIB/Logs/ToxicBridge.log" "$LIB/Logs/ToxicBridge-"{bauen,auval,vorher,nachher}.*

# 4. macOS's record of the installer packages
for id in $(pkgutil --volume "$HOME" --pkgs 2>/dev/null | grep -E '^io\.github\.(flexwrapper|fl-plugin-wrapper)\.'); do
    pkgutil --volume "$HOME" --forget "$id" >/dev/null 2>&1
done
killall -9 AudioComponentRegistrar 2>/dev/null
echo
echo "Done. You can close this window."
