# Shared by tools/install.sh, tools/install_mod.sh and tools/restore_original.sh. Sourced,
# never run.
#
# Both scripts exchange the Aalto 2 bundle of one folder for another bundle, and the
# folder holds a bundle at every moment apart from the instant between the two renames.
# The new bundle is copied in beside the old one under a temporary name and checked
# there, two renames then exchange them, and the old bundle, under the other temporary
# name from the first rename on, is removed last. A run that stops before the first
# rename leaves the folder as it found it; one that stops between the two renames puts
# the previous bundle back.
#
# Nothing here removes a path it has not looked at. Only temporary names are removed, and
# only this run's own: the copy in the plugin folder once this run has made it, the
# previous bundle once this run has moved it to one of the two names there, and the
# temporary backup copy only while this run is making it. What a former run left under
# such a name is refused over and stays where it is. What a bundle is (the vendor's
# build, a modded one, anything else) is decided by tools/bundles.py from the bytes of
# its main executable, and both scripts refuse a bundle they cannot name.
#
# Sourcing this, with `set -eu` in force, also:
# - refuses to run as root: the scripts ask for the password themselves where they need
#   it, and started with sudo they would leave root-owned files in build/ and backup/;
# - takes the folders from AALTO2MOD_INSTALL_DIR and AALTO2MOD_BACKUP_DIR while the
#   working directory is still the caller's (the real plugin folder and the repository's
#   backup/ when they are unset);
# - changes to the repository and installs the exit trap that undoes an interrupted run.

BUNDLE='Aalto 2.vst3'
EXECUTABLE='Contents/MacOS/Aalto 2'
DYLIB='Contents/MacOS/libaalto2mod.dylib'   # the mod, inside the modded bundle
DEFAULT_DIR='/Library/Audio/Plug-Ins/VST3'
BACKUP_NAME='Aalto 2.vst3.orig'
# What the bundle is called while it is copied in (NEW), and what the previous bundle is
# called from the first rename on (OLD). Neither ends in .vst3, so no program takes it
# for a plugin should a run stop and leave it there.
NEW_SUFFIX='.aalto2mod-new'
OLD_SUFFIX='.aalto2mod-old'

# ---- Messages -------------------------------------------------------------------------------

die() {
    # The way out on a refusal or a failure. The exit trap runs after it.
    printf '\n%s\n' "$1" >&2
    exit 1
}

say() { printf '\n%s\n' "$1"; }          # a headline or a step, on stdout
note() { printf '    %s\n' "$1"; }       # a detail under one

# Words for what classify named a bundle.
describe() {
    case $1 in
        vendor) printf "the vendor's Aalto 2 2.0.3" ;;
        modded) printf 'a modded Aalto 2' ;;
        missing) printf 'no Aalto 2' ;;
        *) printf 'something that is neither' ;;
    esac
}

# ---- Facts ----------------------------------------------------------------------------------

# What the bundle at each path given is, one word per line and in that order: vendor
# (Aalto 2 2.0.3 as shipped, by the SHA-256 of its whole binary), modded (its arm64
# slice loads libaalto2mod.dylib), unknown, or missing (nothing is at the path).
classify() { python3 tools/bundles.py classify "$@"; }

# Says the SHA-256 of the binary of the bundle at $1, as a detail under a step. Stops
# the run when it cannot be computed: a shasum that fails prints nothing, and an empty
# hash must not pass for the vendor's or for the mod's. The hash is read into a variable
# first, because a command substitution inside another command's arguments does not make
# that command fail.
note_binary_sha256() {
    binary=$1/$EXECUTABLE
    hash=$(shasum -a 256 "$binary") || die "The SHA-256 of the binary of
    $1
could not be computed (the line above says why)."
    note "SHA-256 of its binary: ${hash%% *}"
}

# ---- Folders --------------------------------------------------------------------------------

absolute() {
    case $1 in
        /*) printf '%s\n' "$1" ;;
        *) printf '%s/%s\n' "$PWD" "${1#./}" ;;
    esac
}

# The path of folder $1 with links resolved; $1 itself when it is not a folder.
physical() {
    (cd "$1" 2>/dev/null && pwd -P) || printf '%s\n' "$1"
}

# Says that the real plugin folder is the one about to be changed, and asks. Only "y" or
# "yes" goes on; anything else, an empty answer from a closed terminal included, stops.
# REAL_FOLDER is set while this file is sourced, for the folder that equals DEFAULT_DIR.
confirm_real_folder() {
    [ "$REAL_FOLDER" = 1 ] || return 0
    printf '\n'
    printf '!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!\n'
    printf '!!   %-62s !!\n' 'THE REAL PLUGIN FOLDER'
    printf '!!   %-62s !!\n' "$DIR"
    printf '!!   %-62s !!\n' 'Every program on this Mac that uses VST3 plugins loads'
    printf '!!   %-62s !!\n' 'what lies in it. Quit them first, Live above all.'
    printf '!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!\n'
    printf '\n%s [y/N] ' "$1"
    read -r answer || answer=
    case $answer in
        y|Y|yes|YES) ;;
        *) die "Not confirmed. Nothing was changed." ;;
    esac
}

# A former run that stopped can leave one of the temporary names in the plugin folder
# behind. Nothing of it is touched by a new run: the user is told what is there and what
# to do with it. Restore checks this pair even when the original is already in place, so
# a leftover from a stopped run is never silently passed over.
check_no_plugin_leftovers() {
    if [ -e "$NEW" ] || [ -L "$NEW" ]; then
        die "A former run stopped before it put this copy in place:
    $NEW
Nothing in it is unique. Remove it and run this again. Nothing was changed."
    fi
    if [ -e "$OLD" ] || [ -L "$OLD" ]; then
        if [ -e "$TARGET" ]; then
            die "A former run stopped before it removed the bundle it replaced:
    $OLD
No program takes it for a plugin under that name. Remove it and run this again.
Nothing was changed."
        fi
        die "A former run stopped between its two renames. No $BUNDLE is in the folder.
The bundle that was there is:
    $OLD
Put it back with:
    mv \"$OLD\" \"$TARGET\"
then run this again. Nothing was changed."
    fi
}

# The same for the temporary name of the backup copy, which only an install makes.
check_no_backup_leftover() {
    if [ -e "$BACKUP_NEW" ] || [ -L "$BACKUP_NEW" ]; then
        die "A former run stopped before its backup copy was complete:
    $BACKUP_NEW
Remove it and run this again. Nothing was changed."
    fi
}

# Both checks, for an install and for a restore that has real work to do.
check_no_leftovers() {
    check_no_plugin_leftovers
    check_no_backup_leftover
}

# ---- Root rights ----------------------------------------------------------------------------

SUDO=

# Runs a command as root when get_root_rights found that needed, as the user otherwise.
privileged() {
    if [ -n "$SUDO" ]; then sudo "$@"; else "$@"; fi
}

# Whether replacing the bundle in folder $1 needs root: the folder must be writable, and
# the bundle that is there must be the user's to move and to remove. A folder with the
# sticky bit, /tmp for one, only lets an owner move what is in it. Every folder of the
# bundle must be writable for the bundle to be removable. With no bundle in the folder
# the writable folder is all it takes.
needs_root() {
    [ -w "$1" ] && [ -x "$1" ] || return 0
    [ -e "$TARGET" ] || [ -L "$TARGET" ] || return 1
    if [ -k "$1" ] && [ ! -O "$TARGET" ]; then
        return 0
    fi
    [ -n "$(/usr/bin/find "$TARGET" -type d ! -exec /bin/test -w {} \; -print -quit)" ]
}

# Gets root rights for what follows when the folder or the bundle to be replaced is not
# the user's to change. The password is asked for here, once, before anything is changed,
# and not in the middle of the exchange.
get_root_rights() {
    if needs_root "$DIR"; then
        say "Root rights are needed: what is in the folder is not yours to change alone."
        note "sudo asks for your password now, and for nothing else until this is done."
        sudo -v || die "sudo did not succeed. Nothing was changed."
        SUDO=sudo
    fi
}

# ---- The exchange ---------------------------------------------------------------------------

# How far the exchange is, for the exit trap:
STAGED=0            # nothing copied yet
# 1: the copy is being made, or made and checked; the folder is as it was
# 2: the first rename is done: the previous bundle is aside, none in its place
# 3: the exchange is done: the new bundle is in place, the previous one aside
# 4: finished

# 1 while this run is making the backup. The install script sets it just before it
# copies the vendor's bundle to the temporary name (BACKUP_NEW) and clears it once the
# copy has its place. The exit trap removes that copy only while this is 1: a run
# refused over a leftover of a former run is refused before this is ever set, and the
# restore script never sets it.
MAKING_BACKUP=0

# After the first rename, puts the previous bundle back and removes the copy: what a run
# does that cannot go on. Nothing to do once it is done, or when there was no previous
# bundle. Returns 0 when everything is back as it was; 1 when the previous bundle could
# not be moved back (it is named, where it is); 2 when the previous bundle is back (when
# there was one) but the copy could not be removed (it is named, where it is). Both
# messages go to stderr.
put_previous_back() {
    result=0
    if [ -e "$OLD" ] && [ ! -e "$TARGET" ] && [ ! -L "$TARGET" ]; then
        privileged mv "$OLD" "$TARGET" || {
            printf '\nThe previous bundle could not be put back. It is kept at:
    %s
' "$OLD" >&2
            return 1
        }
    fi
    if { [ -e "$NEW" ] || [ -L "$NEW" ]; } && ! privileged rm -rf "$NEW"; then
        printf '\nThe copy that was not put in place is left at:
    %s
Remove it, then run this again.
' "$NEW" >&2
        result=2
    fi
    return "$result"
}

# The exit trap. What a run that stops leaves is undone as far as that is safe: a copy
# that was not put in place is removed, after the first rename the previous bundle is
# put back, and the backup copy this run was making goes. Only what this run made: once
# the new bundle is in place nothing is touched any more, and nothing under a temporary
# name that was there before this run is.
cleanup() {
    status=$?
    trap - EXIT HUP INT TERM
    set +e
    if [ "$STAGED" = 1 ] || [ "$STAGED" = 2 ]; then
        put_previous_back
    fi
    if [ "$MAKING_BACKUP" = 1 ] && { [ -e "$BACKUP_NEW" ] || [ -L "$BACKUP_NEW" ]; }; then
        rm -rf "$BACKUP_NEW"
    fi
    exit $status
}

# What to say when the bundle in place fails its check after the exchange.
exchanged_message() {
    if [ -e "$OLD" ]; then
        printf 'The bundle now in place did not pass its check.
The previous bundle is kept, unharmed, at:
    %s
To put it back:
    mv "%s" "%s" && mv "%s" "%s"
' "$OLD" "$TARGET" "$NEW" "$OLD" "$TARGET"
    else
        printf 'The bundle now in place did not pass its check.
There was no bundle in the folder before.
To take it out of the way:
    mv "%s" "%s"
' "$TARGET" "$NEW"
    fi
}

# Exchanges the bundle in folder $DIR for a copy of bundle $1, which must be what $2
# says: vendor or modded. There may be no bundle in the folder. The copy is checked
# before anything moves and the bundle in place is checked after, each time by what it is
# and by its binary being the source's, byte for byte. A step that fails stops the run
# with the folder as it was, and says so.
replace_bundle() {
    source=$1
    kind=$2

    say "Copying the new bundle into the folder"
    note "$NEW"
    STAGED=1
    privileged ditto "$source" "$NEW" ||
        die "The new bundle could not be copied into the folder (the lines above say why).
Nothing in the folder was changed."
    kinds=$(classify "$NEW") || die "The copy could not be read. Nothing in the folder was changed."
    [ "$kinds" = "$kind" ] || die "The copy is not what it should be: $(describe "$kinds"), not
$(describe "$kind"). Nothing in the folder was changed."
    cmp -s "$NEW/$EXECUTABLE" "$source/$EXECUTABLE" ||
        die "The binary of the copy is not the one of
    $source
Nothing in the folder was changed."

    if [ -e "$TARGET" ]; then
        say "Moving the previous bundle aside"
        note "$OLD"
        privileged mv "$TARGET" "$OLD" ||
            die "The previous bundle could not be moved aside (the lines above say why).
Nothing in the folder was changed."
        STAGED=2
    fi
    say "Putting the new bundle in place"
    privileged mv "$NEW" "$TARGET" || {
        if put_previous_back; then
            result=0
        else
            result=$?
        fi
        case $result in
            0)
                STAGED=0
                die "The new bundle could not be moved into place (the lines above say why).
The previous bundle is back where it was: the folder is as it was."
                ;;
            1)
                # Leave STAGED=2: the exit trap retries putting the previous bundle back.
                die "The new bundle could not be moved into place, and the previous bundle
could not be put back. It is kept at:
    $OLD
Put it back with:
    mv \"$OLD\" \"$TARGET\""
                ;;
            *)
                # What was in the folder before is back (or there was nothing); only the
                # copy was left. Do not try again from the exit trap: the message says
                # where to remove it.
                STAGED=0
                if [ -e "$TARGET" ] || [ -L "$TARGET" ]; then
                    die "The new bundle could not be moved into place. The previous bundle is
back where it was, but the copy that was not put in place could not be removed and is
left at:
    $NEW
Remove it, then run this again."
                else
                    die "The new bundle could not be moved into place, and the copy that was
not put in place could not be removed and is left at:
    $NEW
There was no previous bundle in the folder. Remove the copy, then run this again."
                fi
                ;;
        esac
    }
    STAGED=3

    say "Checking the bundle in place"
    kinds=$(classify "$TARGET") || die "$(exchanged_message)"
    [ "$kinds" = "$kind" ] || die "$(exchanged_message)"
    cmp -s "$TARGET/$EXECUTABLE" "$source/$EXECUTABLE" || die "$(exchanged_message)"

    if [ -e "$OLD" ]; then
        say "Removing the previous bundle"
        if ! privileged rm -rf "$OLD"; then
            printf '\nThe new bundle is installed and checked, but the previous one could not be
removed.
It is beside it under a name that is not a plugin name:
    %s
Remove it with:  sudo rm -rf "%s"\n' "$OLD" "$OLD" >&2
            exit 1
        fi
    fi
    STAGED=4
}

# ---- Set up, on sourcing --------------------------------------------------------------------

ROOT=$(cd "$(dirname "$0")/.." && pwd) || die "The repository was not found above $0."

[ "$(id -u)" -ne 0 ] || die "Do not start this with sudo. Run it as yourself: where it needs
your password it asks for it by itself. Nothing was changed."
command -v python3 >/dev/null 2>&1 || die "python3 was not found on the PATH. tools/build.sh needs
it as well, so the mod was not built from this repository yet. Nothing was changed."

DIR=$(absolute "${AALTO2MOD_INSTALL_DIR:-$DEFAULT_DIR}")
BACKUP_DIR=$(absolute "${AALTO2MOD_BACKUP_DIR:-$ROOT/backup}")
cd "$ROOT" || die "Could not change to the repository:
    $ROOT"

TARGET=$DIR/$BUNDLE
NEW=$TARGET$NEW_SUFFIX
OLD=$TARGET$OLD_SUFFIX
BACKUP=$BACKUP_DIR/$BACKUP_NAME
BACKUP_NEW=$BACKUP$NEW_SUFFIX

# Whether DIR is the one folder every program on this Mac scans. Compared with links
# resolved, so a link to it is recognised too.
REAL_FOLDER=0
if [ "$(physical "$DIR")" = "$(physical "$DEFAULT_DIR")" ]; then
    REAL_FOLDER=1
fi

trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
