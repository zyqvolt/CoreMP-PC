#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
    echo "Usage: $0 R3-client-checkout R5-client-checkout" >&2
    exit 2
fi

installer=$(cd -- "$(dirname -- "$0")" && pwd)
manifest="$installer/../launcher/support-files.txt"
payload="$installer/payload"
mkdir -p -- "$installer/build"

support_source() {
    case "$2" in
        bass.dll) printf '%s/third-party/bass/bass.dll\n' "$1" ;;
        d3dx9_25.dll) printf '%s/nsis/d3dx9_25.dll\n' "$1" ;;
        *) printf '%s/nsis/payload/%s\n' "$1" "$2" ;;
    esac
}

for checkout in "$@"; do
    while IFS= read -r file; do
        source=$(support_source "$checkout" "$file")
        if [[ ! -f "$source" ]]; then
            printf 'Missing support file: %s\n' "$source" >&2
            exit 1
        fi
    done < "$manifest"
done

for version in R3 R5; do
    while IFS= read -r file; do
        target="$payload/$version/$file"
        mkdir -p -- "$(dirname -- "$target")"
        cp -- "$(support_source "$1" "$file")" "$target"
    done < "$manifest"
    shift
done

{
    printf '%s\n' '!define COREMP_LOCAL_SUPPORT' '!macro InstallSupport version'
    last_directory=
    while IFS= read -r file; do
        directory=$(dirname -- "$file")
        if [[ "$directory" != "$last_directory" ]]; then
            if [[ "$directory" == . ]]; then
                printf '%s\n' '  SetOutPath "$INSTDIR\${version}"'
            else
                printf '  SetOutPath "$INSTDIR\\${version}\\%s"\n' "${directory//\//\\}"
            fi
            last_directory=$directory
        fi
        printf '  File "payload/${version}/%s"\n' "$file"
    done < "$manifest"
    printf '%s\n' '!macroend' '!macro RemoveSupport version'
    while IFS= read -r file; do
        printf '  Delete "$INSTDIR\\${version}\\%s"\n' "${file//\//\\}"
    done < "$manifest"
    printf '%s\n' '  RMDir "$INSTDIR\${version}\SAMP"' '!macroend'
} > "$payload/support-files.nsh"
