#!/bin/sh
# Installs the built modded Aalto 2 into the user's own VST3 folder, beside the vendor's
# bundle: Aalto 2 Modded.vst3 in ~/Library/Audio/Plug-Ins/VST3/. The vendor's Aalto 2.vst3
# and the system /Library folder that tools/install_mod.sh replaces are left alone.
#
#   The folder:  AALTO2MOD_INSTALL_DIR, or ~/Library/Audio/Plug-Ins/VST3.
#
# No sudo is needed or asked for. To remove the modded bundle:
#   rm -rf "$HOME/Library/Audio/Plug-Ins/VST3/Aalto 2 Modded.vst3"
set -eu

if [ -z "${AALTO2MOD_INSTALL_DIR:-}" ]; then
    : "${HOME:?HOME is not set}"
    AALTO2MOD_INSTALL_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
    export AALTO2MOD_INSTALL_DIR
fi

. "$(dirname "$0")/install_lib.sh"

# install_lib.sh is shared with the scripts that replace the vendor's Aalto 2.vst3; this
# installer puts the modded bundle beside it under its own name instead.
BUNDLE='Aalto 2 Modded.vst3'
TARGET=$DIR/$BUNDLE
NEW=$TARGET$NEW_SUFFIX
OLD=$TARGET$OLD_SUFFIX

# What is at the target: an older modded copy is ours to replace; the vendor's build and
# anything else there are not.
kind=$(classify "$TARGET") || die "What is at
    $TARGET
could not be read (the line above says why). Nothing was changed."
case $kind in
    modded|missing) ;;
    *)
        die "The bundle at
    $TARGET
is $(describe "$kind"). It is not replaced: this installer only puts the modded bundle
there, and replaces an older modded copy. Nothing was changed.
Move that bundle away yourself and run this again." ;;
esac

check_no_plugin_leftovers

confirm_real_folder "Install the modded Aalto 2 into this folder?"

say "This script installs the modded Aalto 2 into your own plugin folder:"
note "$DIR"
if [ "$kind" = missing ]; then
    note "Nothing is there yet; $BUNDLE is added."
else
    note "In it now: $(describe "$kind"); it is replaced by the new build."
fi
say "In this order:"
note "1. build/modded is made up to date with the built dylib and checked"
note "2. the modded bundle is copied into the folder and the copy is checked"
note "3. the copy is exchanged with the copy that is there, if any"
note "4. the previous copy, if any, is removed"
say "No sudo is needed: the folder is yours, and the vendor's Aalto 2.vst3 is left alone."
say "To remove the modded bundle:  rm -rf \"$TARGET\""

say "Making sure that build/modded is up to date with the built dylib"
MODDED=$(python3 tools/bundles.py modded) || die "The modded bundle under build/modded could not be
made (the line above says why). tools/build.sh builds it. Nothing was changed."
note "$MODDED"
# bundles.py checks a content stamp (dylib, pristine binary, patcher sources and the
# bundle's own bytes) and rebuilds on any mismatch. The dylib inside the bundle is
# compared with the built one byte for byte as well before anything is copied.
BUILT=$ROOT/build/libaalto2mod.dylib
cmp -s "$MODDED/$DYLIB" "$BUILT" ||
    die "The dylib inside
    $MODDED
is not the one that was built:
    $BUILT
Nothing was changed. tools/build.sh makes the bundle from the dylib; run it and install
again."

if [ -e "$DIR" ] && [ ! -d "$DIR" ]; then
    die "The plugin folder path
    $DIR
is not a folder. Nothing was changed."
fi
mkdir -p "$DIR" || die "The plugin folder
    $DIR
could not be created (the line above says why). Nothing was changed."

replace_bundle "$MODDED" modded

say "Done. The modded Aalto 2 is installed in your own plugin folder:"
note "$TARGET"
note_binary_sha256 "$TARGET"
say "The vendor's bundle at $DIR/Aalto 2.vst3 (if there is one) was left untouched."
say "To remove the modded bundle:  rm -rf \"$TARGET\""
if [ "$REAL_FOLDER" = 1 ]; then
    note "Start Live and let it rescan the plugins."
else
    note "Start Live and let it rescan the plugins in $DIR."
fi
