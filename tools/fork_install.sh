#!/usr/bin/env bash
# Installs a build of this fork on the Steam Frame with a one-command way back to what was there before.
#
#   ./fork_install.sh [<tarball>] [--no-restart]   install (from the unpacked tarball folder, or a tarball)
#   ./fork_install.sh --rollback [--no-restart]    put back the install, driver registration and settings
#                                                  from before the last fork install
#   ./fork_install.sh --status                     show what is installed and the backups
#
# Before installing it saves, in ~/.local/share/babble-frame-runtime/backups/<time>/:
#   - the current driver folder (~/.local/share/babble-frame-runtime/babble), if there is one,
#   - SteamVR's driver registration (~/.config/openvr/openvrpaths.vrpath),
#   - the Babble settings (~/.config/babble-frame-runtime/settings.json).
# Then it runs the upstream install.sh. The fork's calibration settings are off until you run a calibration, and
# upstream builds ignore them, so the settings file works with both.
set -euo pipefail

root="${HOME}/.local/share/babble-frame-runtime"
dir="${root}/babble"
backups="${root}/backups"
vrpath="${HOME}/.config/openvr/openvrpaths.vrpath"
settings="${HOME}/.config/babble-frame-runtime/settings.json"
here="$(cd "$(dirname "$0")" && pwd)"
restart=true
mode=install
tarball=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --rollback) mode=rollback; shift ;;
    --status) mode=status; shift ;;
    --no-restart) restart=false; shift ;;
    -h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option: $1 (see --help)" >&2; exit 2 ;;
    *) tarball="$1"; shift ;;
  esac
done

version_of() {
  grep -o 'Babble Frame Runtime V[^"]*' "$1/resources/settings/settingsschema.vrsettings" 2>/dev/null | head -1 || true
}

restart_steamvr() {
  if systemctl --user --quiet is-active steamvr.service 2>/dev/null; then
    if $restart; then
      echo "restarting SteamVR"
      systemctl --user restart steamvr.service
    else
      echo "SteamVR keeps the running build until it restarts"
    fi
  fi
}

case "$mode" in
status)
  if [[ -d "$dir" ]]; then
    echo "installed: $(version_of "$dir") in $dir"
    [[ -f "$dir/.fork-build" ]] && echo "  (fork build: $(cat "$dir/.fork-build"))"
  else
    echo "no install in $dir"
  fi
  grep -o '"[^"]*babble[^"]*"' "$vrpath" 2>/dev/null | sed 's/^/registered driver: /' || true
  ls -1 "$backups" 2>/dev/null | sed 's/^/backup: /' || echo "no backups"
  ;;

install)
  [[ "$(uname -m)" == aarch64 ]] || { echo "run this on the headset" >&2; exit 1; }
  [[ -x "$here/install.sh" ]] || { echo "install.sh must be next to this script" >&2; exit 1; }
  stamp="$(date +%Y%m%d-%H%M%S)"
  last="$(ls -1d "$backups"/*/ 2>/dev/null | grep -v "\.restored/$" | sort | tail -1 || true)"
  if [[ -f "$dir/.fork-build" && -n "$last" ]]; then
    # Updating one fork build to another: keep the backup from before the first fork install, so that
    # --rollback still goes straight back to what was there before the fork.
    echo "updating the fork build; --rollback still restores ${last%/}"
  else
    b="$backups/$stamp"
    mkdir -p "$b"
    [[ -d "$dir" ]] && cp -a "$dir" "$b/babble"
    [[ -f "$vrpath" ]] && cp -a "$vrpath" "$b/openvrpaths.vrpath"
    [[ -f "$settings" ]] && cp -a "$settings" "$b/settings.json"
    echo "saved the current state to $b"
  fi
  if [[ -n "$tarball" ]]; then
    "$here/install.sh" "$tarball" --no-restart
  else
    "$here/install.sh" --no-restart
  fi
  echo "$stamp" > "$dir/.fork-build"
  echo "installed: $(version_of "$dir") (fork)"
  echo "to go back: $0 --rollback"
  restart_steamvr
  ;;

rollback)
  b="$(ls -1d "$backups"/*/ 2>/dev/null | grep -v "\.restored/$" | sort | tail -1 || true)"
  [[ -n "$b" ]] || { echo "no backup in $backups" >&2; exit 1; }
  b="${b%/}"
  echo "restoring $b"
  if [[ -d "$b/babble" ]]; then
    tmp="$(mktemp -d "${root}/.babble-rollback.XXXXXX")"
    [[ -d "$dir" ]] && mv "$dir" "$tmp/fork"
    cp -a "$b/babble" "$dir"
    rm -rf "$tmp"
    echo "driver folder restored: $(version_of "$dir")"
  elif [[ -d "$dir" ]]; then
    rm -rf "$dir"
    echo "removed the fork driver folder (there was none before)"
  fi
  if [[ -f "$b/openvrpaths.vrpath" ]]; then
    cp -a "$b/openvrpaths.vrpath" "$vrpath"
    echo "SteamVR driver registration restored"
  fi
  if [[ -f "$b/settings.json" ]]; then
    cp -a "$settings" "$settings.fork-$(date +%Y%m%d-%H%M%S)" 2>/dev/null || true
    cp -a "$b/settings.json" "$settings"
    echo "settings restored (the fork's settings were kept next to it)"
  fi
  mv "$b" "$b.restored"
  restart_steamvr
  ;;
esac
