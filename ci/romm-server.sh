#!/usr/bin/env bash
# ci/romm-server.sh up <state-dir> [oldest|newest]
# ci/romm-server.sh down <state-dir>
#
# up    writes the test library of ci/make_library.py to <state-dir>, starts RomM (the oldest
#       covered release by default) on 127.0.0.1:18091, creates an admin user with a random
#       password and scans the library. It waits until RomM lists every game and the firmware,
#       writes ROMM_E2E_URL, ROMM_E2E_USER, ROMM_E2E_PASSWORD and ROMM_E2E_MANIFEST to
#       <state-dir>/env and prints ROMM_E2E_ENV=<state-dir>/env.
# down  removes the containers, their volumes and <state-dir>.
set -euo pipefail

ci="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
url="http://127.0.0.1:18091"
user="e2e"
wait_seconds=300

usage() {
    echo "Usage: $0 up <state-dir> [oldest|newest] | down <state-dir>" >&2
    exit 2
}

# Only this file's variables: an env file set for another stack doesn't apply.
compose() {
    env -u COMPOSE_ENV_FILES -u COMPOSE_FILE -u COMPOSE_PROJECT_NAME \
        docker compose -f "$ci/romm/compose.yml" -f "$ci/romm/compose.$release.yml" "$@"
}

# Tries a command once a second until it succeeds or the time runs out.
wait_for() {
    local seconds="$1" what="$2" waited
    shift 2
    for ((waited = 0; waited < seconds; waited++)); do
        if "$@" >/dev/null 2>&1; then
            return 0
        fi
        sleep 1
    done
    echo "timed out after ${seconds}s waiting for $what" >&2
    return 1
}

# Docker Hub can drop a download, so this tries again after a pause.
pull_images() {
    local attempt
    for attempt in 1 2 3; do
        if compose pull --quiet >&2; then
            return 0
        fi
        echo "download $attempt of the images failed" >&2
        sleep $((attempt * 10))
    done
    echo "couldn't download the images" >&2
    return 1
}

# True when RomM lists every game file and every firmware file of the manifest, by name and size.
# RomM lists a game before it has added the game's files, so counting games isn't enough.
library_listed() {
    local password="$1" want got
    want="$(jq -c '[.files[] | select(.kind != "firmware") | [(.path | split("/") | last), .size]] | sort' \
        "$state/manifest.json")"
    got="$(curl -fsS -u "$user:$password" "$url/api/roms?limit=100&with_files=true" |
        jq -c '[.items[].files[] | [.file_name, .file_size_bytes]] | sort')"
    [[ "$got" == "$want" ]] || return 1
    want="$(jq -c '[.files[] | select(.kind == "firmware") | [(.path | split("/") | last), .size]] | sort' \
        "$state/manifest.json")"
    got="$(curl -fsS -u "$user:$password" "$url/api/firmware" |
        jq -c '[.[] | [.file_name, .file_size_bytes]] | sort')"
    [[ "$got" == "$want" ]]
}

refuse_foreign_folder() {
    if [[ -e $state && ! -f $state/.romm-e2e ]]; then
        echo "$state wasn't made by $0 up; not removing it" >&2
        exit 2
    fi
}

up() {
    refuse_foreign_folder
    (down) >/dev/null 2>&1 || true
    # Without -p: it fails when someone else made the folder after `down` removed it.
    mkdir -m 700 "$state"
    touch "$state/.romm-e2e"
    python3 -I "$ci/make_library.py" "$state/library" "$state/manifest.json"
    chmod -R a+rX "$state/library"
    chmod 755 "$state"

    local password
    password="$(openssl rand -hex 16)"
    ROMM_E2E_LIBRARY="$state/library"
    ROMM_E2E_DB_PASSWORD="$(openssl rand -hex 16)"
    ROMM_E2E_DB_ROOT_PASSWORD="$(openssl rand -hex 16)"
    ROMM_E2E_SECRET="$(openssl rand -hex 32)"
    export ROMM_E2E_LIBRARY ROMM_E2E_DB_PASSWORD ROMM_E2E_DB_ROOT_PASSWORD ROMM_E2E_SECRET

    pull_images
    compose up -d >&2
    wait_for "$wait_seconds" "RomM to answer" curl -fsS "$url/api/heartbeat"

    # The first user needs no sign-in, only RomM's CSRF cookie and header.
    local jar="$state/cookies" csrf
    curl -fsS -c "$jar" "$url/api/heartbeat" >/dev/null
    csrf="$(awk '$6 == "romm_csrftoken" { print $7 }' "$jar")"
    jq -n --arg u "$user" --arg p "$password" \
        '{username: $u, password: $p, email: "e2e@example.invalid", role: "admin"}' |
        curl -fsS -b "$jar" -c "$jar" -H "x-csrftoken: $csrf" -H "Content-Type: application/json" \
            --data-binary @- "$url/api/users" >/dev/null
    rm -f "$jar"

    curl -fsS -u "$user:$password" -X POST "$url/api/tasks/scan" >/dev/null
    wait_for "$wait_seconds" "RomM to list the test library" library_listed "$password"

    (
        umask 077
        printf 'ROMM_E2E_URL=%s\nROMM_E2E_USER=%s\nROMM_E2E_PASSWORD=%s\nROMM_E2E_MANIFEST=%s\n' \
            "$url" "$user" "$password" "$state/manifest.json" >"$state/env"
    )
    echo "ROMM_E2E_ENV=$state/env"
}

down() {
    # Removes only a folder that `up` made.
    refuse_foreign_folder
    # Compose needs the variables to read the file, though down uses none of them.
    ROMM_E2E_LIBRARY="$state/library" ROMM_E2E_DB_PASSWORD=unused ROMM_E2E_DB_ROOT_PASSWORD=unused \
        ROMM_E2E_SECRET=unused compose down --volumes --remove-orphans >&2
    rm -rf -- "$state"
}

command="${1:-}"
[[ -n ${2:-} ]] || usage
state="$(realpath -m -- "$2")"
release="${3:-oldest}"
[[ $release == oldest || $release == newest ]] || usage
case "$command" in
    up) up ;;
    down) down ;;
    *) usage ;;
esac
