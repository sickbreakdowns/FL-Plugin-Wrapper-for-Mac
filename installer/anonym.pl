#!/usr/bin/perl
# macOS schreibt den Benutzernamen des Erstellers ins Inhaltsverzeichnis eines .pkg (Format xar). Hier wird er durch "root" ersetzt.
use strict; use warnings; use Compress::Zlib; use Digest::SHA qw(sha1);
my ($in, $out) = @ARGV;
open(my $h, '<:raw', $in) or die "$in: $!\n"; local $/; my $b = <$h>; close $h;
my ($magic, $head, $version, $packed, $plain, $alg) = unpack('a4 n n Q> Q> N', $b);
die "Unbekanntes Paketformat\n" if $magic ne 'xar!' || $alg != 1;
my $old = substr($b, $head, $packed); my $toc = uncompress($old);
die "Inhaltsverzeichnis beschaedigt\n" unless defined $toc && length $toc == $plain;
die "Paket ist signiert\n" if $toc =~ /<signature/;
my $heap = $head + $packed;
die "Pruefsumme an unerwarteter Stelle\n" if substr($b, $heap, 20) ne sha1($old);
$toc =~ s{<user>[^<]*</user>}{<user>root</user>}g;
my $new = compress($toc);
open($h, '>:raw', $out) or die "$out: $!\n";
print $h pack('a4 n n Q> Q> N', $magic, $head, $version, length $new, length $toc, $alg), substr($b, 28, $head - 28), $new, sha1($new), substr($b, $heap + 20);
close $h or die "$out: $!\n";
