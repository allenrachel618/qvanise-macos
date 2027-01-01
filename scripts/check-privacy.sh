#!/usr/bin/env bash
# scripts/check-privacy.sh - repository privacy / personal-info gate.
#
# Fails (exit 1) if tracked files contain:
#   - private / intranet IP addresses or SSH account names
#   - local absolute paths (/Users/<name>, C:\Users\<name>, /home/<name>, private/ workspace paths)
#   - device unique identifiers (serial numbers, ECID/unique-chip-id values, device MACs)
#   - cloud-drive / third-party account identifiers or credentials / tokens
#   - timestamped photo filenames or phone numbers in docs
#   - any e-mail address other than the allowed contact e-mail
#
# Allowed exceptions (documented in SECURITY.md):
#   - contact e-mail 1017014456@qq.com
#   - /Users/Shared (macOS system directory, not a personal path)
#   - public protocol MAC constants used by the drivers (AWDL BSSID, mDNS multicast,
#     synthetic USB-gadget test addresses hard-coded by upstream tooling)
#   - upstream copyright / patch-author e-mails in third-party files and patch headers
#
# Usage: bash scripts/check-privacy.sh   (exit 0 == clean)
set -u

cd "$(dirname "$0")/.." || exit 2

ALLOWED_EMAIL="1017014456@qq.com"
FINDINGS=0
ALLOWED_EMAIL_HITS=0

report() {
    printf 'PRIVACY_HIT [%s] %s\n' "$1" "$2"
    FINDINGS=$((FINDINGS + 1))
}

have_git=0
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    have_git=1
fi

# Print matching tracked text lines as "path:line:content".
# (Binary files are skipped by grep -I; when not in a git work tree fall back to grep -r.)
# The checker skips itself because its rule literals would otherwise match their own patterns.
SELF="scripts/check-privacy.sh"
scan() {
    pattern="$1"
    if [ "$have_git" = 1 ]; then
        git grep -n -I -E -e "$pattern" -- . ":(exclude)$SELF" 2>/dev/null || true
    else
        grep -rnI -E --exclude=check-privacy.sh -- "$pattern" . 2>/dev/null | sed 's#^\./##' || true
    fi
}

# List tracked files (or all files when not in git).
list_files() {
    if [ "$have_git" = 1 ]; then
        git ls-files
    else
        find . -type f | sed 's#^\./##' | sort
    fi
}

# ---------------------------------------------------------------------------
# 1. Private / intranet IPv4 addresses
# ---------------------------------------------------------------------------
PAT_IP='(^|[^0-9.])(10\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}|192\.168\.[0-9]{1,3}\.[0-9]{1,3}|172\.(1[6-9]|2[0-9]|3[01])\.[0-9]{1,3}\.[0-9]{1,3})([^0-9.]|$)'
while IFS= read -r line; do
    [ -n "$line" ] && report "private-ip" "$line"
done < <(scan "$PAT_IP")

# ---------------------------------------------------------------------------
# 2. Local absolute paths (allow /Users/Shared) and private/ workspace paths
# ---------------------------------------------------------------------------
PAT_USERPATH='/Users/[A-Za-z0-9_.-]+|[A-Za-z]:\\Users\\[A-Za-z0-9_.-]+|/home/[A-Za-z0-9_.-]+'
while IFS= read -r line; do
    [ -z "$line" ] && continue
    while IFS= read -r m; do
        [ -z "$m" ] && continue
        case "$m" in
            /Users/Shared) ;;
            *) report "local-path" "$line" ;;
        esac
    done < <(printf '%s\n' "$line" | grep -oE "$PAT_USERPATH" || true)
done < <(scan "$PAT_USERPATH")

PAT_PRIVATE='(^|[^A-Za-z0-9_/])private/|private\\'
while IFS= read -r line; do
    [ -n "$line" ] && report "private-workspace-path" "$line"
done < <(scan "$PAT_PRIVATE")

# ---------------------------------------------------------------------------
# 3. Device identifiers: serials, ECID/unique-chip-id values, MAC addresses
# ---------------------------------------------------------------------------
PAT_IDS='G23XJ67G5Q|HGJMG4QYDFVN0Q9P6|PDNT[0-9A-Z]{6,}|unique-chip-id[[:space:]]*[=:][[:space:]]*[0-9a-fA-F]{8,}|(IOPlatformSerialNumber|IOPlatformUUID)[[:space:]]*[=:][[:space:]]*"[^"<]|([Ee][Cc][Ii][Dd])[[:space:]]*[=:]?[[:space:]]*(0x)?[0-9A-Fa-f]{12,}'
while IFS= read -r line; do
    [ -n "$line" ] && report "device-id" "$line"
done < <(scan "$PAT_IDS")

# MAC addresses: allow public protocol / upstream test constants only.
PAT_MAC='([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}'
while IFS= read -r line; do
    [ -z "$line" ] && continue
    bad=0
    while IFS= read -r m; do
        [ -z "$m" ] && continue
        lc=$(printf '%s' "$m" | tr 'A-F' 'a-f')
        case "$lc" in
            00:25:00:ff:94:73|33:33:00:00:00:fb|02:73:68:65:6e:67|02:73:68:65:6e:68) ;;
            *) bad=1 ;;
        esac
    done < <(printf '%s\n' "$line" | grep -oE "$PAT_MAC" || true)
    [ "$bad" = 1 ] && report "mac-address" "$line"
done < <(scan "$PAT_MAC")

# ---------------------------------------------------------------------------
# 4. Cloud-drive / third-party service identifiers and credentials / tokens
# ---------------------------------------------------------------------------
PAT_CLOUD='weiyun|WEIYUN|微云|pdir_key|pan\.baidu\.com|aliyundrive\.com|lanzou[a-z]*\.com|pan\.quark\.cn|drive\.google\.com|dropbox\.com|onedrive\.live\.com|1drv\.ms|mega\.nz|mcporter'
while IFS= read -r line; do
    [ -n "$line" ] && report "cloud-or-account" "$line"
done < <(scan "$PAT_CLOUD")

PAT_TOKEN='ghp_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,}|gho_[A-Za-z0-9]{20,}|ghs_[A-Za-z0-9]{20,}|-----BEGIN [A-Z ]*PRIVATE KEY-----|WEIYUN_MCP_TOKEN|gh-token\.txt'
while IFS= read -r line; do
    [ -n "$line" ] && report "credential-or-token" "$line"
done < <(scan "$PAT_TOKEN")

# Author account names / SSH account patterns (the allowed e-mail is checked separately)
PAT_AUTHOR='chuzu|simskenneth414|unixnu@|C:\\Users\\10170|/Users/10170'
while IFS= read -r line; do
    [ -n "$line" ] && report "account-name" "$line"
done < <(scan "$PAT_AUTHOR")

# ---------------------------------------------------------------------------
# 5. Timestamped photo filenames and phone numbers (in Markdown docs)
# ---------------------------------------------------------------------------
PAT_PHOTO='IMG_[0-9]{8}_[0-9]{6}\.[A-Za-z]+|_photo_now\.jpg|_screen_[A-Za-z0-9_]+\.jpg'
while IFS= read -r line; do
    [ -n "$line" ] && report "photo-filename" "$line"
done < <(scan "$PAT_PHOTO")

PAT_PHONE='(^|[^0-9A-Za-z_=])1[3-9][0-9]{9}([^0-9A-Za-z_.]|$)'
if [ "$have_git" = 1 ]; then
    PHONE_FILES=$(git ls-files '*.md' 2>/dev/null || true)
else
    PHONE_FILES=$(find . -name '*.md' -type f | sed 's#^\./##' | sort)
fi
while IFS= read -r f; do
    [ -z "$f" ] && continue
    while IFS= read -r hit; do
        [ -n "$hit" ] && report "phone-number" "$f:$hit"
    done < <(grep -nI -E -e "$PAT_PHONE" -- "$f" 2>/dev/null || true)
done <<< "$PHONE_FILES"

# ---------------------------------------------------------------------------
# 6. E-mail addresses: only the allowed contact address; upstream attribution
#    in third-party source files and patch headers is kept for license/authorship.
# ---------------------------------------------------------------------------
PAT_EMAIL='[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}'
while IFS= read -r f; do
    [ -z "$f" ] && continue
    case "$f" in
        patches/*|drivers/NativeMetal/cpp/pm4-a740/third_party/*|drivers/QcaBluetooth/linux/*|"$SELF") continue ;;
    esac
    while IFS= read -r hit; do
        [ -z "$hit" ] && continue
        # hit is "LINE:EMAIL"
        email=${hit#*:}
        lc=$(printf '%s' "$email" | tr 'A-Z' 'a-z')
        if [ "$lc" = "$ALLOWED_EMAIL" ]; then
            ALLOWED_EMAIL_HITS=$((ALLOWED_EMAIL_HITS + 1))
        else
            report "email" "$f:$hit"
        fi
    done < <(grep -nI -o -E -e "$PAT_EMAIL" -- "$f" 2>/dev/null || true)
done < <(list_files)

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
if [ "$FINDINGS" -eq 0 ]; then
    printf 'PRIVACY_OK findings=0 allowed_contact_email=%s (occurrences=%d) allowlisted_protocol_macs=4 allowlisted_system_path=/Users/Shared third_party_attribution_emails=excluded\n' \
        "$ALLOWED_EMAIL" "$ALLOWED_EMAIL_HITS"
    exit 0
fi
printf 'PRIVACY_FAILED findings=%d (fix the hits above; allowed contact e-mail: %s)\n' "$FINDINGS" "$ALLOWED_EMAIL" >&2
exit 1
