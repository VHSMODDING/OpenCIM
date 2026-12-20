#!/usr/bin/env bash
set -euo pipefail
umask 077

if [[ $# -gt 2 || ( $# -eq 2 && ! -f "$1" ) ]]; then
    echo 'Usage: bash scripts/setup-macos-signing.sh [DeveloperID.p12] [v0.9.0]'
    exit 1
fi

repo="VHSMODDING/OpenCIM"
tag="v0.9.0"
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
read -rp 'Apple Developer Team ID: ' team_id
if [[ -z "$apple_id" || -z "$team_id" ]]; then
    echo 'Apple ID and Team ID are required.'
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
    read -rsp 'Choose a password for your new .p12 certificate: ' certificate_password
    printf '\n'
    test -n "$certificate_password"
    certificate_dir="$HOME/Library/Application Support/OpenCiM/Signing"
    mkdir -p "$certificate_dir"
    certificate_dir="$(mktemp -d "$certificate_dir/developer-id.XXXXXX")"
    certificate="$certificate_dir/DeveloperID.p12"
    printf '%s\n' "$certificate_password" | openssl pkcs12 -export \
        -inkey "$signing_dir/private.key" -in "$signing_dir/certificate.pem" -out "$certificate" -passout stdin
    printf 'Encrypted certificate saved at %s\n' "$certificate"
else
    read -rsp 'Password for the exported .p12 certificate: ' certificate_password
    printf '\n'
fi

open https://account.apple.com
read -rsp 'Apple app-specific password (Sign-In and Security): ' app_password
printf '\n'
test -n "$app_password"

# Pass sensitive values on standard input, never as command arguments.
base64 < "$certificate" | gh secret set MACOS_CERTIFICATE --repo "$repo"
printf '%s' "$certificate_password" | gh secret set MACOS_CERTIFICATE_PASSWORD --repo "$repo"
printf '%s' "$apple_id" | gh secret set APPLE_ID --repo "$repo"
printf '%s' "$team_id" | gh secret set APPLE_TEAM_ID --repo "$repo"
printf '%s' "$app_password" | gh secret set APPLE_APP_PASSWORD --repo "$repo"
unset certificate_password app_password
gh workflow run release.yml --repo "$repo" --ref main -f "tag=$tag"
