#!/usr/bin/env perl
# Personal-data guard: fails when a tracked text file carries a maintainer's personal data (name, account name, email,
# machine host name, device serial, home path, private LAN address). Source, tests, docs and fixtures use fictional
# names (e.g. "Jordan Appleseed", "alex") and placeholder paths (C:/Users/<you>/...).
#
#   perl tools/check-personal-data.pl      (from anywhere inside the repository; exit 1 and path:line:column on a hit)
#
# It must not itself carry the data, so the names are SHA-256 hashes of lower-cased tokens: every word-like token of
# every tracked text file (whole alphanumeric runs and their camelCase pieces) is hashed and looked up. Matches are
# reported by position only. Generic rules: Windows / WSL home paths, /home/<name> outside the placeholder list below,
# and RFC 1918 host addresses in non-test documentation.
use strict;
use warnings;
use Digest::SHA qw(sha256_hex);

# SHA-256 of the lower-cased tokens to keep out (names, account names, handles, host names, serials, private files).
my %banned = map { $_ => 1 } qw(
    b9352494463399aa6a44ed5e39425b8a0bc39b2fc3d0184ba2583ce9bc4e4c1d
    ef1d2b6347712e143e2a9ea30225d37e80aac013ab0f44bd3ae324e6434521ab
    bd01b0b648c2c64eb1bddd9361d9972ea684b344fedc4d166654a85e8919e7ad
    eb9699eade3406fbadeedb6317205b2b68a560a29a28564c5c91b54179aff360
    b1ad4c337e0c6c51f24b6bbbf86d5f1b940a67f872175744ec7c59b9ad1d8056
    ecfbd0f5069576b8638118585dd1861cfc32aee768f5c8864948fe810b8fbf95
    0003b001c2d8095f1fe013ed3ac36f4f22a18b8ea4a216e866924a22b15ab104
    80fabdea9ae87d4c098d17907a64a85e57b3d9f63a48302b13f73faa43b5150d
);

# Home-path user names that are documented placeholders or fixtures (anything else after /home/ is flagged).
my $placeholder = qr/^(?:[<{\$%\[*.]|user(?:name)?$|you$|name$|me$|example$|someone$|a$|b$|ada$|ann$|ana$|bob$|alex$|jordan$|sam$|admin$|data$|osb$|linuxbrew$|sandbox$|shared$|public$|default$|web_user$|ooidget-website$|builder$|ab$|live$|charles$|broken$|gone$|cara$|ben$|nobody$|root$|ooid$|test$|dev$|owner$|guest$)/i;

my $root = `git rev-parse --show-toplevel 2>/dev/null`;
chomp $root;
die "check-personal-data: not inside a git repository\n" unless $root ne '';
chdir $root or die "check-personal-data: cannot enter $root\n";
open(my $ls, '-|', 'git', 'ls-files', '-z') or die "check-personal-data: git ls-files failed\n";
my @files = split /\0/, do { local $/; <$ls> };
close $ls;

my (%verdict, $hits);
# True when the lower-cased token's hash is banned (cached: most tokens repeat).
sub banned_token {
    my ($t) = @_;
    return $verdict{$t} //= (length($t) <= 40 && $banned{ sha256_hex($t) }) ? 1 : 0;
}

sub report { my ($file, $n, $col, $why) = @_; print "personal data: $file:$n:$col ($why)\n"; $hits++; }

# Line checks that need no hash: home paths, and (in non-test docs) private LAN addresses.
sub check_line_patterns {
    my ($file, $n, $line, $is_doc) = @_;
    while ($line =~ m{(?<![A-Za-z0-9])(?:[A-Za-z]:|/mnt/[a-z]|/[cd])[\\/]+(?i:Users)[\\/]+([^\\/\s"'`)\]>,;:]+)}g) {
        my $user = $1;
        next if $user =~ $placeholder;
        report($file, $n, $-[0] + 1, 'home path');
    }
    while ($line =~ m{(?<![\w./\\-])/home/([^/\\\s"'`)\]>,;:|]+)}g) {
        next if $1 =~ $placeholder;
        report($file, $n, $-[0] + 1, 'home path');
    }
    return unless $is_doc;
    while ($line =~ m{(?<![\d.])(10(?:\.\d{1,3}){3}|172\.(?:1[6-9]|2\d|3[01])(?:\.\d{1,3}){2}|192\.168(?:\.\d{1,3}){2})(?![\d.]*\d|/\d|\.\d)}g) {
        my $ip = $1;
        next if $ip =~ /\.0$/ || $ip =~ /^10\.0\.2\.\d+$/;    # a network address; QEMU's user-mode network
        report($file, $n, $-[0] + 1, 'LAN address');
    }
}

for my $file (@files) {
    next if $file eq q(tools/check-personal-data.pl);    # (the rules below would match their own source)
    next if $file =~ m{(?:^|/)(?:third_party|node_modules|LICENSES)/} || $file =~ m{(?:^|/)[^/]*\.lock$|package-lock\.json$|\.min\.};
    next unless -f $file && -s _ < 8_000_000;
    open(my $fh, '<:raw', $file) or next;
    read($fh, my $head, 4096);
    if (index($head, "\0") >= 0) { close $fh; next }    # binary
    seek($fh, 0, 0);
    my $is_doc = $file =~ m{\.(?:md|txt|rst)$}i && $file !~ m{test}i;
    my $n = 0;
    while (my $line = <$fh>) {
        $n++;
        while ($line =~ /[A-Za-z0-9]+/g) {
            my ($run, $col) = ($&, $-[0] + 1);
            if (banned_token(lc $run)) { report($file, $n, $col, 'name'); next }
            next unless $run =~ /[a-z0-9][A-Z]|[A-Z][A-Z][a-z]/;    # camelCase: also each piece
            for my $piece ($run =~ /[A-Z][a-z0-9]+|[a-z0-9]+|[A-Z]+(?![a-z])/g) {
                report($file, $n, $col, 'name') if banned_token(lc $piece);
            }
        }
        check_line_patterns($file, $n, $line, $is_doc);
    }
    close $fh;
}
exit($hits ? 1 : 0);
