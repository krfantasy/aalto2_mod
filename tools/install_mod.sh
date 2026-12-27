#!/bin/sh
# Puts the modded Aalto 2 in place of the bundle in a plugin folder, keeping the vendor's
# bundle as a backup the first time. What the two install scripts share is in
# tools/install_lib.sh, which this sources; what is here is the course of an install.
#
#   The folder:  AALTO2MOD_INSTALL_DIR, or the real plugin folder
#                /Library/Audio/Plug-Ins/VST3, which is asked about first.
#   The backup:  Aalto 2.vst3.orig in AALTO2MOD_BACKUP_DIR, or in the repository's backup/.
#
# Undo it with tools/restore_original.sh.
set -eu
. "$(dirname "$0")/install_lib.sh"

[ -d "$DIR" ] || die "The folder
    $DIR
does not exist. Nothing was changed."

# What is in the folder, and what is at the place of the backup.
kinds=$(classify "$TARGET" "$BACKUP") || die "What is in the folder
    $DIR
or lies at
    $BACKUP
could not be read (the line above says why). Nothing was changed."
set -- $kinds
kind=$1
backup_kind=$2

case $kind in
    vendor|modded|missing) ;;
    *)
        die "The bundle in the folder
    $TARGET
is neither the vendor's Aalto 2 2.0.3 nor a modded one. It is not replaced: it could be
a newer Aalto 2. Nothing was changed.
To install over it anyway, move that folder away yourself and run this again." ;;
esac

check_no_leftovers

# The backup is made from the vendor's bundle itself, the first time only. One that is
# already there is verified and never overwritten. A modded bundle is replaced only when
# the backup is there: without it nothing could undo the install.
backup_is_not_the_vendors() {
    printf "The backup at
    %s
is not the vendor's Aalto 2 2.0.3 (by the SHA-256 of its binary). restore_original.sh
restores from it, and this script never overwrites it. Nothing was changed.
Move that folder away and run this again.%s" "$BACKUP" "$1"
}

case $kind in
    vendor)
        case $backup_kind in
            missing) backup_action=make ;;
            vendor) backup_action=check ;;
            *) die "$(backup_is_not_the_vendors "
The new backup is then made from the bundle that is in the folder.")" ;;
        esac ;;
    modded)
        case $backup_kind in
            vendor) backup_action=check ;;
            missing) die "There is no backup of the vendor's bundle at
    $BACKUP
so nothing could undo a new install. Nothing was changed.
Put a copy of the vendor's bundle there and run this again." ;;
            *) die "$(backup_is_not_the_vendors '')" ;;
        esac ;;
    missing)
        case $backup_kind in
            missing) backup_action=none ;;
            vendor) backup_action=check ;;
            *) die "$(backup_is_not_the_vendors '')" ;;
        esac ;;
esac

say "This script puts the modded Aalto 2 into this folder:"
note "$DIR"
note "In it now: $(describe "$kind")."
note "The backup of the vendor's bundle:"
note "$BACKUP"
case $backup_action in
    make) note "It is made now, from the bundle that is in the folder." ;;
    check) note "It is there already; the SHA-256 of its binary is checked." ;;
    none) note "There is none, so no backup is made, and restore_original.sh will have
    nothing to restore from." ;;
esac
say "In this order:"
note "1. the backup, if any is to be made, is made and checked"
note "2. the modded bundle is copied into the folder and the copy is checked"
note "3. the copy is exchanged with what is in the folder"
note "4. what was in the folder is removed"
if needs_root "$DIR"; then
    note "Before all that, sudo asks for your password once: what is in the folder is not
    yours to change alone."
fi
say "To undo it:  tools/restore_original.sh"

confirm_real_folder "Replace it with the modded Aalto 2?"

say "Making sure that build/modded is up to date with the built dylib"
MODDED=$(python3 tools/bundles.py modded) || die "The modded bundle under build/modded could not be
made (the line above says why). tools/build.sh builds it. Nothing was changed."
note "$MODDED"
# bundles.py checks a content stamp (dylib, pristine binary, patcher sources and the
# bundle's own bytes) and rebuilds on any mismatch. The dylib inside the bundle is
# compared with the built one byte for byte as well before anything is exchanged.
BUILT=$ROOT/build/libaalto2mod.dylib
cmp -s "$MODDED/$DYLIB" "$BUILT" ||
    die "The dylib inside
    $MODDED
is not the one that was built:
    $BUILT
Nothing was changed. tools/build.sh makes the bundle from the dylib; run it and install
again."

get_root_rights

case $backup_action in
    make)
        say "Keeping the vendor's bundle as the backup"
        note "$BACKUP"
        mkdir -p "$BACKUP_DIR"
        # From here until the copy has its place it is this run's alone: the exit trap
        # removes it when the run stops in between.
        MAKING_BACKUP=1
        ditto "$TARGET" "$BACKUP_NEW" || die "The vendor's bundle could not be copied to the backup
(the lines above say why). Nothing in the folder was changed."
        kinds=$(classify "$BACKUP_NEW") || kinds=unknown
        [ "$kinds" = vendor ] || die "The backup copy did not pass its check. Nothing in the folder
was changed."
        mv "$BACKUP_NEW" "$BACKUP" || die "The backup could not be moved into place (the lines above
say why). Nothing in the folder was changed."
        MAKING_BACKUP=0
        note "Checked: the vendor's build 2.0.3."
        ;;
    check)
        say "The backup of the vendor's bundle is there"
        note "$BACKUP"
        note "Checked: the vendor's build 2.0.3."
        ;;
esac

replace_bundle "$MODDED" modded

say "Done. The modded Aalto 2 is in place:"
note "$TARGET"
note_binary_sha256 "$TARGET"
if [ "$backup_action" != none ]; then
    say "The vendor's bundle is kept at:"
    note "$BACKUP"
fi
say "To put the original back:  tools/restore_original.sh"
if [ "$REAL_FOLDER" = 1 ]; then
    note "Start Live and let it rescan the plugins."
fi
