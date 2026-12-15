#!/usr/bin/env bash
# Cache the precise tool archives vcpkg requires before it follows release redirects.
set -euo pipefail
metadata=$1
arch=$2
downloads=$3
mkdir -p "$downloads"

tools=$(node - "$metadata" "$arch" <<'JAVASCRIPT'
const [metadata, arch] = process.argv.slice(2);
const tools = JSON.parse(require("fs").readFileSync(metadata, "utf8")).tools;
for (const name of ["cmake", "ninja"]) {
    const tool = tools.find(item => item.name === name && item.os === "windows" &&
        (item.arch === arch || (arch === "amd64" && item.arch === "x64")));
    if (!tool || !tool.archive || !tool.sha512 || !tool.url)
        throw new Error("Missing vcpkg tool metadata for " + name + " on " + arch);
    process.stdout.write([tool.archive, tool.sha512, tool.url].join("\t") + "\n");
}
JAVASCRIPT
)
while IFS=$'\t' read -r archive sha url; do
    [[ "$archive" =~ ^[A-Za-z0-9._-]+$ && "$sha" =~ ^[0-9a-f]{128}$ && "$url" == https://github.com/* ]]
    curl -fsSL --retry 3 --retry-all-errors "$url?run=${GITHUB_RUN_ID:-local}-${GITHUB_RUN_ATTEMPT:-0}" -o "$downloads/$archive"
    printf '%s  %s\n' "$sha" "$downloads/$archive" | sha512sum -c -
done <<< "$tools"
