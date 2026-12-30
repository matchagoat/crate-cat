# Von build.sh und release.sh eingebunden. fresh_build_dir <Ordner>: Wurde der Build-Ordner für eine andere Kopie des
# Projekts eingerichtet, baut Ninja still deren alten Quelltext. Dann alles darin löschen (nur die Build-Nummer bleibt).
fresh_build_dir() {
    local dir="$1" source number
    [ -f "$dir/CMakeCache.txt" ] || return 0
    source=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$dir/CMakeCache.txt")
    [ "$source" -ef "$PWD" ] && return 0
    echo "== Build-Ordner gehörte zu „${source}“ – wird für $PWD neu eingerichtet"
    number=$(cat "$dir/.build_number" 2>/dev/null || true)
    rm -rf "$dir"
    mkdir -p "$dir"
    [ -z "$number" ] || echo "$number" > "$dir/.build_number"
}
