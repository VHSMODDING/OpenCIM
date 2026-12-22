#!/usr/bin/env bash
set -euo pipefail
umask 077

if [[ $# -gt 2 || ( $# -eq 2 && ! -f "$1" ) ]]; then
    echo 'Usage: bash scripts/setup-macos-signing.sh [DeveloperID.p12] [v1.0.0]'
    exit 1
fi

repo="VHSMODDING/OpenCIM"
tag="v1.0.0"
certificate=""
if [[ $# -eq 2 ]]; then
    certificate="$1"
    tag="$2"
elif [[ $# -eq 1 ]]; then
    if [[ "$1" == v* ]]; then tag="$1"; else certificate="$1"; fi
fi
[[ "$tag" == v* ]]
if [[ -n "$certificate" ]]; then test -f "$certificate"; fi

gh auth status
read -rp 'Apple ID: ' apple_id
if [[ -z "$apple_id" ]]; then
    echo 'Apple ID is required.'
    exit 1
fi

if [[ -z "$certificate" ]]; then
    signing_dir="$(mktemp -d "${TMPDIR:-/tmp}/opencim-signing.XXXXXX")"
    trap 'rm -rf "$signing_dir"' EXIT
    openssl req -new -newkey rsa:2048 -nodes -keyout "$signing_dir/private.key" \
        -out "$signing_dir/OpenCiM.certSigningRequest" -subj "/CN=OpenCiM Developer ID/emailAddress=$apple_id"
    open https://developer.apple.com/account/resources/certificates/add
    open "$signing_dir"
    printf '\nSelect Developer ID Application and upload OpenCiM.certSigningRequest.\n'
    printf 'Download the issued certificate (.cer) and enter its full path below.\n'
    read -rp 'Downloaded certificate path: ' issued
    test -f "$issued"
    openssl x509 -inform DER -in "$issued" -out "$signing_dir/certificate.pem"
    openssl x509 -in "$signing_dir/certificate.pem" -noout -subject | grep -F 'Developer ID Application'
    while true; do
        IFS= read -rsp 'Choose a password for your new .p12 certificate: ' certificate_password < /dev/tty
        printf '\n'
        IFS= read -rsp 'Confirm the .p12 password: ' confirmation < /dev/tty
        printf '\n'
        if [[ -n "$certificate_password" && "$certificate_password" == "$confirmation" ]]; then break; fi
        echo 'Passwords must match and cannot be empty. Try again.'
    done
    unset confirmation
    certificate_dir="$HOME/Library/Application Support/OpenCiM/Signing"
    mkdir -p "$certificate_dir"
    certificate_dir="$(mktemp -d "$certificate_dir/developer-id.XXXXXX")"
    certificate="$certificate_dir/DeveloperID.p12"
    printf '%s\n' "$certificate_password" | openssl pkcs12 -export \
        -inkey "$signing_dir/private.key" -in "$signing_dir/certificate.pem" -out "$certificate" -passout stdin
    printf 'Encrypted certificate saved at %s\n' "$certificate"
else
    certificate_password=""
fi

# Read the leaf certificate only. Allow retries if the password was mistyped.
while true; do
    if [[ -z "$certificate_password" ]]; then
        IFS= read -rsp 'Password for the exported .p12 certificate: ' certificate_password < /dev/tty
        printf '\n'
    fi
    if subject="$(printf '%s\n' "$certificate_password" | openssl pkcs12 -in "$certificate" \
        -clcerts -nokeys -passin stdin 2>/dev/null | openssl x509 -noout -subject -nameopt RFC2253 2>/dev/null)"; then
        break
    fi
    echo 'The .p12 password was rejected. Enter the password chosen when exporting the certificate (Ctrl+C to cancel).'
    certificate_password=""
done

# The Team ID is the organizational unit in the Developer ID certificate.
if [[ "$subject" != *'CN=Developer ID Application:'* ]]; then
    echo 'A Developer ID Application certificate is required.'
    exit 1
fi
team_id="$(printf '%s\n' "$subject" | sed -nE 's/.*[,=]OU=([A-Z0-9]{10})(,.*)?$/\1/p')"
if [[ ! "$team_id" =~ ^[A-Z0-9]{10}$ ]]; then
    echo 'Could not read the Apple Developer Team ID from the certificate.'
    exit 1
fi
printf 'Apple Developer Team ID: %s\n' "$team_id"

open https://account.apple.com
app_password=""
while [[ -z "$app_password" ]]; do
    IFS= read -rsp 'Apple app-specific password (Sign-In and Security): ' app_password < /dev/tty
    printf '\n'
done

# Pass sensitive values on standard input, never as command arguments.
base64 < "$certificate" | gh secret set MACOS_CERTIFICATE --repo "$repo"
printf '%s' "$certificate_password" | gh secret set MACOS_CERTIFICATE_PASSWORD --repo "$repo"
printf '%s' "$apple_id" | gh secret set APPLE_ID --repo "$repo"
printf '%s' "$team_id" | gh secret set APPLE_TEAM_ID --repo "$repo"
printf '%s' "$app_password" | gh secret set APPLE_APP_PASSWORD --repo "$repo"
unset certificate_password app_password
if gh release view "$tag" --repo "$repo" >/dev/null 2>&1; then
    gh workflow run release.yml --repo "$repo" --ref main -f "tag=$tag" -f macos_only=true
else
    gh workflow run release.yml --repo "$repo" --ref main -f "tag=$tag"
fi
