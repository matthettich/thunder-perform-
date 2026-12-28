#!/bin/bash
# The window as pictures, in every state, at the three sizes of docs/DESIGN-PLAN.md. usage: [BUILD=folder] shots.sh OUTDIR (python3 with Pillow)
O=${1:?usage: shots.sh OUTDIR}; R=$(cd "$(dirname "$0")/../.." && pwd); mkdir -p "$O/home"; S=${BUILD:-$R/build}/app/thunder_perform_shot; W=$R/tests/fixtures/sine.flac
shot(){ n=$1; shift; for z in "desk 1280 800" "flat 843 543" "fold 475 694"; do set -- $z "$@"; k=$1 w=$2 h=$3; shift 3; $S --home $O/home --out $O/$k-$n.ppm --size $w $h "$@" >/dev/null || echo "FAILED $k-$n"; done; }
shot 4x4 --playing --seconds 3
shot play --grid 8 8 --playing --seconds 3
shot eq --grid 8 8 --playing --seconds 3 --eq
shot fx --grid 8 8 --playing --seconds 3 --fx
shot sends --grid 8 8 --playing --seconds 3 --sends
shot midi --grid 8 8 --midi
shot cue --grid 8 8 --cue
shot set --grid 8 8 --set-panel
shot edit-on --grid 8 8 --playing --seconds 3 --edit-on
shot error --grid 8 8 --playing --seconds 3 --error
shot long --grid 8 8 --playing --seconds 3 --queue --long
shot short --grid 4 4 --playing --seconds 3
shot edit --grid 8 8 --import $W --seconds 1.5
shot edge --grid 8 8 --import $W --edge 2 --seconds 1.5
shot warp --grid 8 8 --import $W --warp 2 --seconds 3
shot unsaved --grid 8 8 --playing --seconds 3 --unsaved
shot ask-open --grid 8 8 --playing --seconds 3 --ask-open
shot ask-quit --grid 8 8 --playing --seconds 3 --ask-quit
shot ask-phone --grid 8 8 --playing --seconds 3 --ask-open --one-set
shot ask-phone-saved --grid 8 8 --playing --seconds 3 --ask-open --one-set --saved
shot stems --grid 8 8 --stems x.thunder
shot groups --grid 8 8 --stems x.thunder --groups
shot groups-list --grid 8 8 --stems x.thunder --groups --list
shot stems16 --grid 16 16 --stems x.thunder
shot play16 --grid 16 16 --playing --seconds 3 --queue --long
shot midi16 --grid 16 16 --midi --playing --seconds 3 --queue
shot edit16 --grid 16 16 --import $W --seconds 1.5
shot eq16 --grid 16 16 --playing --seconds 3 --eq --marks
# A phone on its side, and sizes between: phone layout up to 1060 of content.
for z in "694 475" "800 380" "600 900" "1000 600" "1060 700"; do set -- $z
  for s in "play --grid 8 8 --playing --seconds 3" "edit-on --grid 8 8 --edit-on" "eq --grid 8 8 --eq" "stems --grid 8 8 --stems x.thunder"; do
    n=${s%% *}; $S --home $O/home --out $O/$1x$2-$n.ppm --size $1 $2 ${s#* } >/dev/null || echo "FAILED $1x$2-$n"; done; done
shot marks --grid 8 8 --playing --seconds 3 --marks
shot marks-eq --grid 8 8 --playing --seconds 3 --marks --eq
shot marks16 --grid 16 16 --playing --seconds 3 --marks
shot repeat --grid 8 8 --playing --seconds 3 --repeat
# A desk at other sizes: one page down to the short window, which falls back to pages.
for z in "1280 560" "1280 600" "1280 720" "1100 700" "1440 900" "1920 1080"; do set -- $z
  for s in "marks --grid 8 8 --playing --seconds 3 --marks" "set --grid 8 8 --set-panel" "midi --grid 8 8 --midi"; do
    n=${s%% *}; $S --home $O/home --out $O/$1x$2-$n.ppm --size $1 $2 ${s#* } >/dev/null || echo "FAILED $1x$2-$n"; done; done
shot levels --grid 8 8 --playing --seconds 3 --levels
shot queue --grid 8 8 --playing --seconds 3 --queue
shot queue4 --playing --seconds 3 --queue
shot miditags --grid 8 8 --midi --playing --seconds 3 --queue
shot queue-eq --grid 8 8 --playing --seconds 3 --queue --eq
shot pages --grid 8 40 --playing --seconds 3 --queue
shot bothpages --grid 32 40 --playing --seconds 3
python3 - "$O" <<'P'
import sys,glob,os
from PIL import Image
for f in glob.glob(sys.argv[1]+'/*.ppm'): Image.open(f).save(f[:-3]+'png'); os.remove(f)
P
ls $O
