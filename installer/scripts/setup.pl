#!/usr/bin/perl
# Richtet die installierten Plugins fuer Logic ein:
# 1. Fuer jedes Preset aus FL Studio eine kleine .aupreset-Datei, in denselben Unterordnern wie in FL Studio:
#      ~/Library/Audio/Presets/Image-Line/<Plugin>/<Unterordner>/<Preset>.aupreset
#    Die Dateien verweisen nur auf das Preset im FL-Studio-Ordner. Eigene Presets bleiben unangetastet.
# 2. Fuer Toxic Biohazard ein leeres FL-Projekt, in dem nur Toxic liegt, gebaut aus Dateien der eigenen FL-Installation:
#      ~/Library/Application Support/FL Plugin Wrapper/Start.aupreset
# Liest nur in FL Studio. Perl, weil es im Gegensatz zu Python auf jedem Mac vorhanden ist.
# SPDX-License-Identifier: AGPL-3.0-or-later
use strict;
use warnings;
use File::Basename qw(dirname);
use File::Find ();
use File::Path qw(make_path);
use MIME::Base64;

my $home = $ENV{HOME};
my $components = "$home/Library/Audio/Plug-Ins/Components";
my $target = "$home/Library/Audio/Presets/Image-Line";
my $plutil = $ENV{FPW_PLUTIL} || '/usr/bin/plutil';

sub slurp { my ($f) = @_; open(my $h, '<:raw', $f) or return undef; local $/; my $d = <$h>; close $h; return $d; }
sub spit { my ($f, $d) = @_; make_path(dirname($f)); open(my $h, '>:raw', $f) or die "$f: $!\n"; print $h $d; close $h or die "$f: $!\n"; }
sub xml { my ($t) = @_; $t =~ s/&/&amp;/g; $t =~ s/</&lt;/g; $t =~ s/>/&gt;/g; return $t; }
sub code { return unpack('N', $_[0]); }
sub plist { open(my $h, '-|', $plutil, '-convert', 'xml1', '-o', '-', $_[0]) or return ''; local $/; my $d = <$h>; close $h; return defined $d ? $d : ''; }

sub find_fl { # neueste Installation, wie findFl() in PluginEngine.cpp
    return $ENV{FPW_FL_DIR} if $ENV{FPW_FL_DIR};
    my ($best, $folder) = (-1, undef);
    opendir(my $d, '/Applications') or return undef;
    for my $app (readdir $d) {
        next unless $app =~ /^FL Studio.*\.app$/;
        my $dir = "/Applications/$app/Contents/Resources/FL";
        next unless -d "$dir/Plugins/Fruity";
        my $number = $app =~ /^FL Studio (\d+)/ ? $1 : 0;
        ($best, $folder) = ($number, $dir) if $number > $best;
    }
    return $folder;
}

sub is_ours { my $d = slurp($_[0]); return defined $d && $d =~ m{<key>jucePluginState</key>\s*<data>\s*RlBXU}; } # "FPWP"

sub presets {
    my ($fl, $name, $folder, $type, $code, $maker) = @_;
    my $source = "$fl/Data/Patches/Plugin presets/$folder";
    return unless -d $source;
    my @files;
    File::Find::find({ no_chdir => 1, wanted => sub { push @files, substr($_, length($source) + 1) if -f $_ && /\.fst$/i } }, $source);
    return unless @files;
    my $listing = "$target/$name/.fl-presets";
    my %before = map { $_ => 1 } split /\n/, (slurp($listing) // '');
    my (%now, $kept);
    for my $file (sort @files) {
        (my $place = $file) =~ s/\.[^.\/]*$/.aupreset/;
        my $out = "$target/$name/$place";
        if (-e $out && ! is_ours($out)) { $kept++; next; } # vom Nutzer selbst angelegt oder ueberschrieben
        (my $title = $file) =~ s{^.*/}{}; $title =~ s/\.[^.]*$//;
        spit($out, qq{<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0">\n<dict>\n}
            . "\t<key>data</key>\n\t<data>\n\t</data>\n\t<key>jucePluginState</key>\n\t<data>" . encode_base64("FPWP$file", '') . "</data>\n"
            . "\t<key>manufacturer</key>\n\t<integer>" . code($maker) . "</integer>\n\t<key>name</key>\n\t<string>" . xml($title) . "</string>\n"
            . "\t<key>subtype</key>\n\t<integer>" . code($code) . "</integer>\n\t<key>type</key>\n\t<integer>" . code($type) . "</integer>\n"
            . "\t<key>version</key>\n\t<integer>0</integer>\n</dict>\n</plist>\n");
        $now{$place} = 1;
    }
    for my $old (grep { ! $now{$_} } keys %before) { # gibt es in FL Studio nicht mehr
        next if $old =~ m{(^|/)\.\.(/|$)};
        unlink "$target/$name/$old" if -f "$target/$name/$old" && is_ours("$target/$name/$old");
    }
    spit($listing, join("\n", sort keys %now) . "\n");
    print "$name: " . scalar(keys %now) . " presets" . ($kept ? ", kept $kept of your own" : '') . "\n";
}

# ---- Toxic Biohazard ----
sub read_fl { # FL-Datei in (Ereignis, Rohdaten) zerlegen
    my ($data) = @_;
    die "Unbekanntes FL-Format\n" unless defined $data && substr($data, 0, 4) eq 'FLhd' && substr($data, 14, 4) eq 'FLdt';
    my $end = 22 + unpack('V', substr($data, 18, 4));
    die "FL-Datei beschaedigt\n" if $end > length $data;
    my ($i, @events) = (22);
    while ($i < $end) {
        my $kind = ord substr($data, $i++, 1);
        my $size = $kind < 64 ? 1 : $kind < 128 ? 2 : 4;
        if ($kind >= 192) {
            my $shift = 0; $size = 0;
            while ($i < $end) { my $c = ord substr($data, $i++, 1); $size |= ($c & 127) << $shift; $shift += 7; last if $c < 128; }
        }
        push @events, [$kind, substr($data, $i, $size)]; $i += $size;
    }
    die "FL-Datei beschaedigt\n" if $i != $end;
    return (substr($data, 0, 14), @events);
}
sub write_fl {
    my ($head, @events) = @_;
    my $out = '';
    for (@events) {
        my ($kind, $value) = @$_;
        $out .= chr $kind;
        if ($kind >= 192) { my $n = length $value; while ($n > 127) { $out .= chr($n & 127 | 128); $n >>= 7; } $out .= chr $n; }
        $out .= $value;
    }
    return $head . 'FLdt' . pack('V', length $out) . $out;
}
sub toxic {
    my ($fl) = @_;
    my $au = $ENV{FPW_TOXIC_AU} || '/Library/Audio/Plug-Ins/Components/FL Studio.component';
    die "Das FL-Studio-AU fehlt\n" unless -d $au;
    my $project = slurp("$fl/Data/Templates/Minimal/Empty/Empty.flp");
    my @found;
    File::Find::find({ no_chdir => 1, wanted => sub { push @found, $_ if m{/Toxic Biohazard\.fst$} } }, "$fl/Data/Patches/Plugin database/Generators");
    die "Toxic Biohazard ist in FL Studio nicht vorhanden\n" unless @found;
    my ($head, @events) = read_fl($project);
    die "Projekt liess sich nicht verlustfrei lesen\n" if write_fl($head, @events) ne $project;
    my (undef, @p) = read_fl(slurp((sort @found)[0]));
    my %preset = map { $_->[0] => $_->[1] } @p;
    my $wrapper = $preset{212};
    substr($wrapper, 16, 4) = pack('V', unpack('V', substr($wrapper, 16, 4)) | 1 | 4); # Fenster offen und vom FL-Hauptfenster geloest
    # Der eine Sampler-Kanal des leeren Projekts wird zu Toxic
    my ($first) = grep { $events[$_][0] == 64 } 0 .. $#events;
    die "Leeres Projekt ohne Kanal\n" unless defined $first;
    my ($last) = grep { $_ > $first && $events[$_][0] == 143 } 0 .. $#events;
    die "Leeres Projekt sieht anders aus als erwartet\n" if ! defined $last || 1 != grep { $_->[0] == 64 } @events[0 .. $last - 1];
    my @channel;
    for (@events[$first .. $last - 1]) {
        my ($kind, $value) = @$_;
        if ($kind == 21) { $value = "\x02"; }
        elsif ($kind == 212) { $value = $wrapper; }
        elsif ($kind == 201 || $kind == 203 || $kind == 155 || $kind == 128) { $value = $preset{$kind}; }
        push @channel, [$kind, $value];
        push @channel, [213, $preset{213}] if $kind == 128;
    }
    my $flp = write_fl($head, @events[0 .. $first - 1], @channel, @events[$last .. $#events]);

    my $state = plist("$au/Contents/Resources/Default.aupreset");
    $state =~ m{<key>vstdata</key>\s*<data>(.*?)</data>}s or die "Unbekannter Plugin-Zustand\n";
    my $data = decode_base64($1);
    my $at = index($data, 'FLhd');
    die "Unbekannter Plugin-Zustand\n" if substr($data, 0, 4) ne 'CcnK' || substr($data, 8, 4) ne 'FPCh' || $at < 60;
    die "Laengen passen nicht\n" if unpack('N', substr($data, 4, 4)) != length($data) - 8 || unpack('N', substr($data, 56, 4)) != length($data) - 60;
    $data = substr($data, 0, $at) . $flp;
    substr($data, 4, 4) = pack('N', length($data) - 8);
    substr($data, 56, 4) = pack('N', length($data) - 60);
    my $base64 = encode_base64($data, '');
    $state =~ s{(<key>vstdata</key>\s*<data>).*?(</data>)}{$1$base64$2}s;
    $state =~ s{(<key>name</key>\s*<string>)[^<]*}{$1Toxic Biohazard} or die "Zustand ohne Namen\n";
    # Kennung des Plugins, das den Zustand laedt (in der Datei von Image-Line steht eine alte)
    my $info = plist("$au/Contents/Info.plist");
    $info =~ s/^.*?<key>AudioComponents<\/key>//s or die "Unbekanntes FL-Studio-AU\n";
    for my $key (qw(type subtype manufacturer)) {
        $info =~ m{<key>$key</key>\s*<string>(....)</string>} or die "Unbekanntes FL-Studio-AU\n";
        my $number = code($1);
        $state =~ s{(<key>$key</key>\s*<integer>)-?\d+}{$1$number} or die "Zustand ohne $key\n";
    }
    spit("$home/Library/Application Support/FL Plugin Wrapper/Start.aupreset", $state);
    print "Toxic Biohazard: Startzustand angelegt\n";
}

my $fl = find_fl();
if (! defined $fl) { print "FL Studio not found in /Applications\n"; exit 0; }
print "FL Studio: $fl\n";
for (split /\n/, slurp(dirname($0) . '/plugins.txt')) {
    next if /^#/ || ! /\|/;
    my (undef, $name, $folder, $code, $maker, $effect, undef, $group) = split /\|/;
    next unless (slurp("$components/$name.component/Contents/Info.plist") // '') =~ m{<string>\Q$maker\E</string>};
    eval {
        if ($group eq 'bridge') { toxic($fl); }
        else { presets($fl, $name, ($effect ? 'Effects/' : 'Generators/') . $folder, $effect ? 'aufx' : 'aumu', $code, $maker); }
        1;
    } or print "$name: $@";
}
