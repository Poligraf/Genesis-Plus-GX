#!/bin/sh
# Genesis Plus GX launcher for Pandory DX. Lives in <card>/roms_pandory/scripts/; the game is in <card>/pandory/genesis/.
# It starts the emulator with its game browser (Mega Drive / Genesis, Master System, Game Gear, SG-1000, Sega CD).
# Switches, as empty files in <card>/pandory/genesis/ (see README.txt):
#   debug      writes genesis.log with the start-up lines and the frame timing (profile) line every 2 seconds
#   noskip     never leave a picture undrawn when the game runs late
#   nothread   draw the picture on the emulation's own thread
BIN_NAME="genesis_plus_gx"
GAME_DIR=""
for DIR in \
    "/media/usb0/pandory/genesis" \
    "/media/sdcard/pandory/genesis" \
    "/mnt/sdcard/pandory/genesis" \
    "/media/mmcblk1p1/pandory/genesis"
do
    if [ -x "${DIR}/${BIN_NAME}" ]; then GAME_DIR="$DIR"; break; fi
done
if [ -z "$GAME_DIR" ]; then echo "ERROR: Could not find ${BIN_NAME}" >&2; exit 1; fi
cd "$GAME_DIR" || exit 1
for GOV in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
    echo performance > "$GOV" 2>/dev/null
done

# Where the game browser starts: <card>/roms_md; if that folder is missing, <card>/roms_pandory/genesis, else <card>/pandory/genesis/roms
CARD="${GAME_DIR%/pandory/genesis}"
if [ -d "${CARD}/roms_md" ]; then GPGX_ROM_DIR="${CARD}/roms_md"
elif [ -d "${CARD}/roms_pandory/genesis" ]; then GPGX_ROM_DIR="${CARD}/roms_pandory/genesis"
else GPGX_ROM_DIR="${GAME_DIR}/roms"; fi
export GPGX_ROM_DIR

# Sound (CLAUDE.md 8.1, playbook 6.3): the stock sound setup first, then the stock card. SDL's "default" can be busy.
[ -x /usr/bin/av_config_hp.sh ] && /usr/bin/av_config_hp.sh --set-playback internal >/dev/null 2>&1
amixer cset name='Playback Path' 'HP' >/dev/null 2>&1
AUDIODEV=internal; export AUDIODEV
HOLD=""; for P in $(fuser /dev/snd/pcmC*p 2>/dev/null); do case "$P" in *[!0-9]*) continue;; esac; HOLD="$HOLD $P($(cat /proc/$P/comm 2>/dev/null))"; done   # BusyBox fuser: no -v

if [ -e "${GAME_DIR}/noskip" ]; then GPGX_FRAMESKIP=0; export GPGX_FRAMESKIP; fi
if [ -e "${GAME_DIR}/nothread" ]; then GPGX_RENDER_THREAD=0; export GPGX_RENDER_THREAD; fi

if [ -e "${GAME_DIR}/debug" ]; then
    LOG="${GAME_DIR}/genesis.log"
    GPGX_PROFILE=1; export GPGX_PROFILE
    echo "governor: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null)" > "$LOG"
    echo "stack limit: $(ulimit -s), $(grep -E 'MemAvailable|MemFree' /proc/meminfo 2>/dev/null | head -1)" >> "$LOG"
    echo "volume: mixer at $(amixer cget name='Master Playback Volume' 2>/dev/null | sed -n 's/.*: values=//p')" >> "$LOG"
    echo "rom folder: ${GPGX_ROM_DIR}" >> "$LOG"
    echo "audio: /tmp/alsa_device.cfg = $(cat /tmp/alsa_device.cfg 2>/dev/null), AUDIODEV=$AUDIODEV, card held by:${HOLD:- nobody}" >> "$LOG"
else
    LOG=/dev/null
fi

# The game's own volume starts at 10% (menu: Volume; kept in settings.cfg): the mixer starts at its maximum.
# BIOS files, saves/ and settings.cfg live in the game folder; HOME is set for the game only.
set -- ./"$BIN_NAME" "$@"
HOME="$GAME_DIR" \
    "$@" >> "$LOG" 2>&1
EXIT_CODE=$?
echo "${BIN_NAME} exit code: $EXIT_CODE (128 + n: killed by signal n)" >> "$LOG"
unset BIN_NAME GAME_DIR DIR GOV LOG CARD
exit "$EXIT_CODE"
