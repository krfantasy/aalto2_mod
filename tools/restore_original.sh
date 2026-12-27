#!/bin/sh
# Puts the vendor's Aalto 2 back in place of the modded one in a plugin folder, from the
# backup that tools/install_mod.sh made. What the two scripts share is in
# tools/install_lib.sh, which this sources; what is here is the course of a restore.
#
#   The folder:  AALTO2MOD_INSTALL_DIR, or the real plugin folder
#                /Library/Audio/Plug-Ins/VST3, which is asked about first.
#   The backup:  Aalto 2.vst3.orig in AALTO2MOD_BACKUP_DIR, or in the repository's backup/.
#
# To have the mod again: tools/install_mod.sh.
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

# A leftover copy or previous bundle in the plugin folder is reported even when the
# original is already in place: "nothing to do" must not hide something a stopped run
# left beside it. The backup folder's leftover is checked below, only when this run is
# going to do the work; a no-op restore never touches that folder.
check_no_plugin_leftovers

case $kind in
    vendor)
        # Its whole binary has the vendor's SHA-256: it is the original.
        say "The original Aalto 2 is already in place. Nothing to do."
        note "$TARGET"
        note_binary_sha256 "$TARGET"
        exit 0
        ;;
    modded|missing) ;;
    *)
        die "The bundle in the folder
    $TARGET
is neither the vendor's Aalto 2 2.0.3 nor a modded one. It is not replaced: it could be
a newer Aalto 2. Nothing was changed."
        ;;
esac

case $backup_kind in
    vendor) ;;
    missing)
        die "There is no backup of the vendor's bundle at
    $BACKUP
Nothing was changed. tools/install_mod.sh makes that backup when it runs on a folder
that holds the vendor's bundle."
        ;;
    *)
        die "The backup at
    $BACKUP
is not the vendor's Aalto 2 2.0.3 (by the SHA-256 of its binary), so it is not put
back. Nothing was changed."
        ;;
esac

check_no_backup_leftover

say "This script puts the original Aalto 2 back into this folder:"
note "$DIR"
note "In it now: $(describe "$kind")."
note "From the backup:"
note "$BACKUP"
say "In this order:"
note "1. the backup is copied into the folder and the copy is checked"
note "2. the copy is exchanged with what is in the folder"
note "3. what was in the folder is removed"
if needs_root "$DIR"; then
    note "Before all that, sudo asks for your password once: what is in the folder is not
    yours to change alone."
fi
say "To have the mod again:  tools/install_mod.sh"

confirm_real_folder "Replace it with the original Aalto 2?"

get_root_rights

replace_bundle "$BACKUP" vendor

say "Done. The original Aalto 2 is back:"
note "$TARGET"
note_binary_sha256 "$TARGET"
note "That is the SHA-256 of the vendor's build 2.0.3."
