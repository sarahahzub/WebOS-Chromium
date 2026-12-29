#!/bin/sh
# shellcheck shell=dash  # busybox sh has the same -ef, -nt and "ulimit -c"
# bin/run.sh: starts the browser. bin/run (the launcher, package/launcher/cnrun.c) runs it inside webOS's Developer Mode
# jail as the app's own user: no root, /tmp is RAM, the app folder is writable flash. It must exec the browser, because
# LSM only shows windows from the launched app's process tree. busybox sh only.
# Starting a program costs a TV about 7 ms, so the shell does what it can itself (read, case, ${x#y}) and reads each file
# once; grep and sed run only where a file may be large.
case "$0" in
/*/bin/run.sh) D=${0%/bin/run.sh} ;;	# as the launcher calls it
*) D=$(cd "$(dirname "$0")/.." && pwd) ;;
esac
ID=${D##*/}
NL='
'
T=${CN_RUN_DIR:-/tmp/$ID}	# the launcher takes another folder when this one belongs to root (cnrun.c, pick_run_dir)
[ -d "$T/tmp" ] || mkdir -p "$T/tmp"
[ -n "$CN_RUN_DIR" ] || chmod 700 "$T"	# the launcher has done it
# Profile and disk cache go on flash: the folder that already has a profile, else $D/data (mkipk.py ships it writable),
# else /media/developer/$ID, else /tmp (RAM, lost at a reboot). Logs, shared memory and option files stay in /tmp.
S=
w() {
	[ -d "$1/profile" ] && [ -d "$1/cache" ] || mkdir -p "$1/profile" "$1/cache" 2>/dev/null || return 1
	true 2>/dev/null > "$1/profile/.w"
}
for c in "$D/data" "/media/developer/$ID"; do
	[ -d "$c/profile/Default" ] && w "$c" && { S=$c; break; }
done
[ -n "$S" ] || for c in "$D/data" "/media/developer/$ID"; do w "$c" && { S=$c; break; }; done
[ -n "$S" ] || S=$T
[ -d "$S/profile" ] && [ -d "$S/cache" ] || mkdir -p "$S/profile" "$S/cache"
# media.opts (options for troubleshooting and tests): opt = a line is exactly this word, has = the text is somewhere in it,
# optval = $V is what follows the last "$1", up to a character that is not in the set $2
OPTS=$NL
while read -r l || [ -n "$l" ]; do OPTS=$OPTS$l$NL; done 2>/dev/null < "$T/media.opts"
opt() { case "$OPTS" in *"$NL$1$NL"*) return 0 ;; esac; return 1; }
has() { case "$OPTS" in *"$1"*) return 0 ;; esac; return 1; }
optval() { V=; case "$OPTS" in *"$1"*) V=${OPTS##*"$1"}; V=${V%%[!$2]*} ;; esac; }
line1() { L1=; read -r L1 2>/dev/null < "$1"; }	# the first line of a file
# Country for Chrome's search engine list (--search-engine-choice-country). Chrome gets it from Google's variations
# service, which a Chromium build doesn't use, so webOS's settings service is asked. An app may ask for one key per call,
# and webOS 4.4 refuses the call. "country" is ISO 3166 alpha-3. The call takes up to 1 s: it runs in the background, and
# $S/country keeps the answer for the next start. Only a start without that file waits for it (at most 2 s). The outcome
# goes to $T/country.txt.
CQ=$T/country.reply HQ=$T/hdr.reply DQ=$T/dovi.reply
# Removed first: a file left by root can't be written. Then `true`, because a failed `: > FILE` ends the script (busybox).
rm -f "$CQ" "$HQ" "$DQ"
true 2>/dev/null > "$CQ"
ISO3="ABWAW AFGAF AGOAO AIAAI ALAAX ALBAL ANDAD AREAE ARGAR ARMAM ASMAS ATAAQ ATFTF ATGAG AUSAU AUTAT AZEAZ BDIBI BELBE BENBJ BESBQ BFABF BGDBD BGRBG BHRBH BHSBS BIHBA BLMBL BLRBY BLZBZ BMUBM BOLBO BRABR BRBBB BRNBN BTNBT BVTBV BWABW CAFCF CANCA CCKCC CHECH CHLCL CHNCN CIVCI CMRCM CODCD COGCG COKCK COLCO COMKM CPVCV CRICR CUBCU CUWCW CXRCX CYMKY CYPCY CZECZ DEUDE DJIDJ DMADM DNKDK DOMDO DZADZ ECUEC EGYEG ERIER ESHEH ESPES ESTEE ETHET FINFI FJIFJ FLKFK FRAFR FROFO FSMFM GABGA GBRGB GEOGE GGYGG GHAGH GIBGI GINGN GLPGP GMBGM GNBGW GNQGQ GRCGR GRDGD GRLGL GTMGT GUFGF GUMGU GUYGY HKGHK HMDHM HNDHN HRVHR HTIHT HUNHU IDNID IMNIM INDIN IOTIO IRLIE IRNIR IRQIQ ISLIS ISRIL ITAIT JAMJM JEYJE JORJO JPNJP KAZKZ KENKE KGZKG KHMKH KIRKI KNAKN KORKR KWTKW LAOLA LBNLB LBRLR LBYLY LCALC LIELI LKALK LSOLS LTULT LUXLU LVALV MACMO MAFMF MARMA MCOMC MDAMD MDGMG MDVMV MEXMX MHLMH MKDMK MLIML MLTMT MMRMM MNEME MNGMN MNPMP MOZMZ MRTMR MSRMS MTQMQ MUSMU MWIMW MYSMY MYTYT NAMNA NCLNC NERNE NFKNF NGANG NICNI NIUNU NLDNL NORNO NPLNP NRUNR NZLNZ OMNOM PAKPK PANPA PCNPN PERPE PHLPH PLWPW PNGPG POLPL PRIPR PRKKP PRTPT PRYPY PSEPS PYFPF QATQA REURE ROURO RUSRU RWARW SAUSA SDNSD SENSN SGPSG SGSGS SHNSH SJMSJ SLBSB SLESL SLVSV SMRSM SOMSO SPMPM SRBRS SSDSS STPST SURSR SVKSK SVNSI SWESE SWZSZ SXMSX SYCSC SYRSY TCATC TCDTD TGOTG THATH TJKTJ TKLTK TKMTM TLSTL TONTO TTOTT TUNTN TURTR TUVTV TWNTW TZATZ UGAUG UKRUA UMIUM URYUY USAUS UZBUZ VATVA VCTVC VENVE VGBVG VIRVI VNMVN VUTVU WLFWF WSMWS YEMYE ZAFZA ZMBZM ZWEZW"
# $V = the value of the key $2 in the answer in the file $1 (one JSON object), without quotes, or nothing
json_of() {
	V=; r=
	while read -r l || [ -n "$l" ]; do r="$r$l "; done 2>/dev/null < "$1"
	case "$r" in *"\"$2\""*) ;; *) return 1 ;; esac
	V=${r#*"\"$2\""}; V=${V#*:}; V=${V#"${V%%[! ]*}"}
	case "$V" in '"'*) V=${V#?}; V=${V%%\"*} ;; *) V=${V%%[,\} ]*} ;; esac
}
# $CC = the alpha-2 code from a settings answer in $1, or nothing
cc_of() {
	CC=
	json_of "$1" country || return 0
	case "$V" in [A-Z][A-Z][A-Z]) ;; *) return 0 ;; esac
	case " $ISO3 " in *" $V"[A-Z][A-Z]" "*) CC=" $ISO3 "; CC=${CC#*" $V"}; CC=${CC%% *} ;; esac
}
# luna_ask URI PAYLOAD FILE: the answer goes to FILE. luna-send-pub ends when its stdin closes, so a sleep holds it open
# until the answer (-w: at most 2.5 s).
luna_ask() { sleep 3 | luna-send-pub -n 1 -w 2500 "$1" "$2" > "$3" 2>&1; }
( luna_ask luna://com.webos.service.settings/getSystemSettings '{"category":"option","keys":["country"]}' "$CQ"
  cc_of "$CQ"; line1 "$S/country"
  [ -n "$CC" ] && [ "$L1" != "$CC" ] && echo "$CC" > "$S/country" ) </dev/null >/dev/null 2>&1 &
# HDR (patch 0077): whether the TV is an HDR model, asked and kept ($S/tvhdr) the same way. Only when the launcher can
# pass HDR on ($CN_MEDIA_HDR) and media.opts doesn't decide it (hdr=on/off).
true 2>/dev/null > "$HQ"
hdr_of() { json_of "$1" tv.model.supportHDR; case "$V" in true|false) ;; *) V= ;; esac; }
if [ "$CN_MEDIA_HDR" = 1 ] && ! has hdr=on && ! has hdr=off; then
	( luna_ask luna://com.webos.service.config/getConfigs '{"configNames":["tv.model.supportHDR"]}' "$HQ"
	  hdr_of "$HQ"; line1 "$S/tvhdr"
	  [ -n "$V" ] && [ "$L1" != "$V" ] && echo "$V" > "$S/tvhdr" ) </dev/null >/dev/null 2>&1 &
fi
# Dolby Vision (patch 0087): the same for tv.config.supportDolbyHDRContents, kept in $S/tvdovi. A question of its own, so
# a TV that doesn't know the key still answers the one above. Only a plain true counts as support.
true 2>/dev/null > "$DQ"
dovi_of() {
	json_of "$1" returnValue || return 0
	json_of "$1" tv.config.supportDolbyHDRContents; [ "$V" = true ] || V=false
}
if [ "$CN_MEDIA_HDR" = 1 ] && ! has dovi=on && ! has dovi=off; then
	( luna_ask luna://com.webos.service.config/getConfigs '{"configNames":["tv.config.supportDolbyHDRContents"]}' "$DQ"
	  dovi_of "$DQ"; line1 "$S/tvdovi"
	  [ -n "$V" ] && [ "$L1" != "$V" ] && echo "$V" > "$S/tvdovi" ) </dev/null >/dev/null 2>&1 &
fi
# Size of the TV's menu layer, for placing a video inside a page on webOS 4 (osd_small in the launcher, which reads
# $T/osd.txt). Asked the same way and kept in $S/tvosd for the next start.
if [ "$CN_NDL_API" = old ]; then
	cp "$S/tvosd" "$T/osd.txt" 2>/dev/null
	( luna_ask luna://com.webos.service.config/getConfigs '{"configNames":["tv.model.osdResolution"]}' "$T/osd.reply"
	  o=$(sed -n 's/.*"tv.model.osdResolution" *: *"\{0,1\}\([0-9][0-9]*\).*/\1/p' "$T/osd.reply" 2>/dev/null | head -n 1)
	  [ -n "$o" ] && echo "$o" > "$T/osd.txt" && [ "$(cat "$S/tvosd" 2>/dev/null)" != "$o" ] &&
		echo "$o" > "$S/tvosd" ) </dev/null >/dev/null 2>&1 &
fi
# one-time move of a profile made by older versions in /tmp
[ "$S" != "$T" ] && [ -d "$T/profile/Default" ] && [ ! -d "$S/profile/Default" ] && cp -a "$T/profile/." "$S/profile/" && rm -rf "$T/profile"
# once, after the move: cp -a copies the RAM profile's own mode (755) onto the folder
[ -f "$S/profile/.m700" ] || { chmod 700 "$S/profile" "$S/cache" 2>/dev/null; true 2>/dev/null > "$S/profile/.m700"; }
# Native apps get neither XDG_RUNTIME_DIR nor EGL_PLATFORM from SAM.
export XDG_RUNTIME_DIR=/tmp/xdg EGL_PLATFORM=wayland
export HOME=$S TMPDIR=$T/tmp XDG_CACHE_HOME=$S/cache XDG_CONFIG_HOME=$S
export LANG=${LANG:-en_US.UTF-8}
# Chrome uses the TV's fontconfig, whose rules turn every family into LG Display with full hinting (fonts.conf).
export FONTCONFIG_FILE=$D/fonts.conf
# No Google API keys in this build: "no" hides Chromium's "Google API keys are missing" bar, and patch 0059 then sends
# nothing to accounts.google.com. $S/google-keys may hold the user's own keys (three lines: GOOGLE_API_KEY=,
# GOOGLE_DEFAULT_CLIENT_ID= and GOOGLE_DEFAULT_CLIENT_SECRET=; mode 600). Then sync stays on.
GK=no GC=no GS=no SYNC_OFF=--disable-sync
if [ -f "$S/google-keys" ]; then
	k() { sed -n "s/^$1=\([A-Za-z0-9._-]*\)[[:space:]]*\$/\1/p" "$S/google-keys" | head -1; }
	a=$(k GOOGLE_API_KEY) b=$(k GOOGLE_DEFAULT_CLIENT_ID) c=$(k GOOGLE_DEFAULT_CLIENT_SECRET)
	[ -n "$a" ] && [ -n "$b" ] && [ -n "$c" ] && GK=$a GC=$b GS=$c SYNC_OFF=
fi
export GOOGLE_API_KEY=$GK GOOGLE_DEFAULT_CLIENT_ID=$GC GOOGLE_DEFAULT_CLIENT_SECRET=$GS
# Chrome's --class becomes the Wayland app id; patch 0011 sends it as the webOS "appId" window property (LSM only
# shows windows with the launched app's id).
APPID_FLAGS="--class=$ID"
B=$D/browser
# Extra flags, one per line, '#' comments: $D/browser.flags (shipped) and $T/browser.flags (for troubleshooting).
EXTRA=
for f in "$D/browser.flags" "$T/browser.flags"; do
	[ -f "$f" ] || continue
	while read -r l || [ -n "$l" ]; do case "$l" in '#'*) ;; *) EXTRA="$EXTRA$l " ;; esac; done < "$f"
done
GONE=	# what is left over from the last start, deleted in one go below
set -- "$S/profile/Singleton"* "$NL" "$@"
while [ "$1" != "$NL" ]; do { [ -e "$1" ] || [ -L "$1" ]; } && GONE=1; shift; done; shift
# No core dumps: the TV writes them into the working directory, and a few hundred MB fill the small app partition so
# that the next install fails. Crash reports still go to $T.
ulimit -c 0
cd "$T"
# edit FILE EXPRESSION: sed -i for Chrome's settings files (one JSON object). busybox's own -i also replaces the file when
# the disk was too full for the end of the copy.
edit() {
	sed "$2" "$1" > "$1.tmp" 2>/dev/null && case "$(tail -c 2 "$1.tmp")" in *'}') mv -f "$1.tmp" "$1" && return ;; esac
	rm -f "$1.tmp"
}
# webOS ends the browser with a kill, which leaves "Crashed" in Preferences; it is reset below, so that no "restore
# pages?" bubble appears.
P=$S/profile/Default/Preferences
NEWPROF=; [ -f "$P" ] || NEWPROF=1   # Chrome has never run with this profile (used by the handover below)
# One grep finds everything this script wants to know from Chrome's two settings files and from TV Tools' storage (LevelDB
# files, see TVS below); FOUND has one "file:text" per line.
TVT=ikkplgnegbekkbamfelhaeahnaddgnma	# TV Tools' id
LS=$S/profile/Local\ State
LX="$S/profile/Default/Local Extension Settings/$TVT"
FOUND=$(grep -a -H -o -E '"exit_type":"Crashed"|"exited_cleanly":false|"bookmark_bar"|"pinned_extensions"|"extensions":\{|"restore_on_startup":[0-9]+|"high_efficiency_mode"|"performance_tuning":\{|"intervention_notification":\{[^}]*|"newtab":\[\{"active":true,"entry":"chrome-extension://'$TVT'/home\.html"\}\]|"memProfile":"(auto|full|medium|saver)"|"lite":("(auto|on|off)"|true|false)|"memReset":"[0-9a-f]{32}"|"screenSaver":"(auto|off)"|"dolbyVision":"(on|off)"' \
	"$P" "$LS" "$LX"/*.log "$LX"/*.ldb 2>/dev/null)
PF=$NL LF=$NL	# what is in Preferences and in Local State
IFS=$NL; set -f
for l in $FOUND; do case "$l" in "$P:"*) PF=$PF${l#"$P:"}$NL ;; "$LS:"*) LF=$LF${l#"$LS:"}$NL ;; esac; done
unset IFS; set +f
case "$PF" in *'"exit_type":"Crashed"'*|*'"exited_cleanly":false'*)
	edit "$P" 's/"exit_type":"Crashed"/"exit_type":"Normal"/; s/"exited_cleanly":false/"exited_cleanly":true/' ;;
esac
# The bookmarks bar is on: a new profile starts with that preference, an
# existing profile gets it once if it never had a bookmark_bar setting.
[ -d "$S/profile/Default" ] || mkdir -p "$S/profile/Default"
# TV Tools (ext/tvtools, id fixed by the "key" in its manifest) is pinned to the toolbar once, so the remote reaches
# it without the puzzle menu; if the user unpins it later, that choice stays.
if [ ! -f "$P" ]; then
	echo '{"bookmark_bar":{"show_on_all_tabs":true},"extensions":{"pinned_extensions":["'$TVT'"]}}' > "$P"
else
	case "$PF" in *'"bookmark_bar"'*) ;; *) edit "$P" '1s/^{/{"bookmark_bar":{"show_on_all_tabs":true},/' ;; esac
	case "$PF" in
	*'"pinned_extensions"'*) ;;
	*'"extensions":{'*) edit "$P" '1s/"extensions":{/"extensions":{"pinned_extensions":["'$TVT'"],/' ;;
	*) edit "$P" '1s/^{/{"extensions":{"pinned_extensions":["'$TVT'"]},/' ;;
	esac
fi
# Each launch starts with the start page only: webOS ends Chrome with a kill, and Chrome would then restore every old
# tab. The session stays if the user chose "Continue where you left off" (restore_on_startup 1 or 6). The decision goes
# to $T/session.txt. Preferences also holds the key under protection.macs with a quoted hash, so only a numeric value
# counts.
RESTORE=; case "$PF" in *'"restore_on_startup":'*) RESTORE=${PF#*'"restore_on_startup":'}; RESTORE=${RESTORE%%"$NL"*} ;; esac
case "$RESTORE" in
1|6) echo "restore_on_startup $RESTORE: last session kept" > "$T/session.txt" ;;
*)	echo "restore_on_startup ${RESTORE:-not set}: last session deleted, fresh start" > "$T/session.txt"
	SESS=
	for f in Sessions "Current Session" "Current Tabs" "Last Session" "Last Tabs"; do [ -e "$S/profile/Default/$f" ] && SESS=1; done
	[ -n "$SESS" ] && { GONE=; rm -rf "$S/profile/Default/Sessions" "$S/profile/Default/Current Session" "$S/profile/Default/Current Tabs" \
		"$S/profile/Default/Last Session" "$S/profile/Default/Last Tabs" "$S/profile/Singleton"*; } ;;
esac
[ -z "$GONE" ] || rm -f "$S/profile/Singleton"*
# The app id changed from org.nativechromium.browser to io.github.sarahahzub.chromium, which runs as another user and
# can't read the old profile. The old app's last release (it has bin/moved-to) leaves copies of the bookmarks, history
# and icons in its data/handover at every start and opens moved.html; this app copies them into its profile once (see
# "Order" below for users who open it first). Passwords and cookies don't move. Other apps can read the copies until the
# old app is removed (the page says so).
HF="Bookmarks History History-journal History-wal Favicons Favicons-journal Favicons-wal"
MOVED_URL=
if [ -f "$D/bin/moved-to" ]; then
	for HO in "$D/data/handover" "/media/developer/$ID/handover"; do
		rm -rf "$HO.new" && mkdir -p "$HO.new" 2>/dev/null || continue
		for f in $HF; do [ -f "$S/profile/Default/$f" ] && cp "$S/profile/Default/$f" "$HO.new/"; done
		chmod 755 "$HO.new"; chmod 644 "$HO.new"/* 2>/dev/null
		rm -rf "$HO" && mv "$HO.new" "$HO" && break
	done
	MOVED_URL=file://$D/moved.html
fi
case "$ID" in io.github.sarahahzub.chromium) OLD=org.nativechromium.browser ;; *) OLD= ;; esac
# Order: users may open the new app before the old one has left its copy. Chrome then makes its own (empty) History
# and Favicons, which a fill-only import would never replace. So when a new profile starts while the old app is
# installed without a copy, .handover-wait records the time, and for 14 days the copy replaces those files when it
# turns up. After 14 days History and Favicons are only filled in when missing, so weeks of use in the new app are
# never overwritten. Bookmarks come over whenever the new app has no bookmarks of its own.
HWAIT=$S/profile/.handover-wait
if [ -n "$OLD" ] && [ ! -f "$S/profile/.handover-done" ]; then
	WAIT=
	if [ -f "$HWAIT" ]; then
		t=$(cat "$HWAIT" 2>/dev/null); now=$(date +%s)
		case "$t" in ''|*[!0-9]*) t=0 ;; esac
		if [ $((now - t)) -lt 1209600 ]; then WAIT=1; else rm -f "$HWAIT"; fi
	fi
	HAVE=
	for HO in "/media/developer/apps/usr/palm/applications/$OLD/data/handover" "/media/developer/$OLD/handover"; do
		[ -f "$HO/Bookmarks" ] || [ -f "$HO/History" ] || continue
		HAVE=1
		for f in Bookmarks History Favicons; do
			[ -f "$HO/$f" ] || continue
			if [ "$f" = Bookmarks ]; then   # never over bookmarks the user made in the new app
				grep -q '"type": *"url"' "$S/profile/Default/$f" 2>/dev/null && continue
			elif [ -s "$S/profile/Default/$f" ]; then
				[ -n "$WAIT" ] || continue
			fi
			cp "$HO/$f" "$S/profile/Default/$f"
			rm -f "$S/profile/Default/$f-journal" "$S/profile/Default/$f-wal" "$S/profile/Default/$f-shm"
			for x in journal wal; do   # SQLite's log of that file (History is in WAL mode): newer rows may be only there
				[ -f "$HO/$f-$x" ] && cp "$HO/$f-$x" "$S/profile/Default/"
			done
		done
		echo "$(date) from $HO" > "$S/profile/.handover-done"
		rm -f "$HWAIT"
		break
	done
	# no copy yet, a new profile, and the old app is installed: wait for its copy (see above)
	[ -z "$HAVE" ] && [ -n "$NEWPROF" ] && [ -f "/media/developer/apps/usr/palm/applications/$OLD/appinfo.json" ] &&
		date +%s > "$HWAIT"
fi

if [ -x "$B/chrome" ]; then
	# UI scale: --window-size is in DIP on Chromium 159, so 1280x720 at 1.5x gives a sharp 1920x1080 window
	# (patch 0032).
	# Memory (the app gets roughly 700 MB on a TV):
	#   --disable-rgba-4444-textures   low-end mode rasters into 16-bit tiles, and light greys turned white with GPU
	#                                  raster (the New Tab search box vanished)
	#   --disable-dev-shm-usage        the TV's /dev/shm is a 64 MB tmpfs; with 2+ renderers it filled up and the
	#                                  renderer died ("Aw, Snap!"). Shared memory lives in /tmp instead.
	#   --in-process-gpu               no separate GPU process
	#   --disable-site-isolation-trials, IsolateOrigins/site-per-process off   no process per site (see PAGES below)
	#   --isolate-origins=https://challenges.cloudflare.com   except Cloudflare's challenge frame: in the page's renderer
	#                                  the site refuses the passed check (issue #11)
	#   --disable-component-extensions-with-background-pages, --disable-sync   fewer background processes
	#   NetworkServiceInProcess2 on, AudioServiceOutOfProcess off               two utility processes fewer
	#   WebUIToolbar*, WebUIReloadButton, WebUILocationBar, WebUIOmnibox*Popup off   native toolbar and omnibox
	#                                  popups, no extra hidden renderers
	#   --js-flags                     reaches the browser process only (pages: V8F below)
	#   --mse-*-buffer-size-limit-mb   caps how much video a page buffers (YouTube kept ~90 s)
	# GPU: the TV's PowerVR/Mali GLES drivers (patch 0019, validating command decoder); the flags follow LG's own web
	#   app manager with a smaller GPU memory budget.
	#   --use-cmd-decoder=validating   the passthrough decoder needs ANGLE extensions the TV drivers lack (no WebGL)
	#   WebGPUService, WebGPUBlobCache off   Dawn on the TV's GLES driver killed the GPU thread, and with
	#                                  --in-process-gpu the whole browser; pages fall back to WebGL/canvas
	# HardwareMediaKeyHandling off: Chrome sends media keys over D-Bus (MPRIS), which the TV lacks; off, they reach the
	#   page as keydown and TV Tools plays/pauses.
	# Priority: webOS gives the foreground app nice -8 and every Chrome thread inherits it, so Chrome starved LG's own
	#   services (volume OSD, input). This loop puts Chrome's threads back to nice 0 (no root needed), except the
	#   threads that pace video and frames (compositor, GPU, media, audio): at nice 0 they were preempted and video
	#   froze for ~0.5 s every few seconds. It ends with Chrome.
	( while sleep 3; do
		kill -0 $$ 2>/dev/null || exit 0   # $$ becomes Chrome's pid
		for c in /proc/[0-9]*; do
			[ "$c/exe" -ef "$B/chrome" ] || continue   # shell builtin, no fork per process
			for t in $c/task/*; do
				read -r s < "$t/stat" 2>/dev/null || continue
				read -r nm < "$t/comm" 2>/dev/null
				case "$nm" in Compositor*|VizCompositor*|CrGpuMain|Chrome_InProcGp*|Media*|Audio*|Video*) continue ;; esac
				set -- ${s##*) }
				[ "${17:-0}" -lt 0 ] 2>/dev/null && renice 0 -p "${t##*/}" >/dev/null 2>&1
			done
		done
	done ) </dev/null >/dev/null 2>&1 &
	# Memory guard: one heavy page can take the last free memory within seconds, and the TV then swaps until its watchdog
	# resets it. Chrome's own memory pressure (patch 0064) only discards background tabs. This loop looks once a second and
	# kills one renderer when the TV is thrashing: less than 100 MB available and, for 4 s in a row, 8000 pages (32 MB)
	# swapped in per second or 25% of the time stalled on memory (/proc/pressure/memory); or less than 12 MB available. Low
	# memory alone is normal on these TVs. Background pages go first: their renderers have an oom_score_adj above 300 (patch
	# 0131), and their tabs load again when the user goes back to them. The renderer in front goes only if no other has
	# 20 MB of its own to give, or if that wasn't enough; its tab shows "Aw, Snap!". $T/guard.log lists kills and near
	# misses. media.opts "guard=off" turns it off. $$ becomes Chrome's pid after the exec below, so the loop ends with
	# Chrome.
	if ! has guard=off; then
		( GMB=12 GST=25 GSW=8000 GHI=100 n=0 lf= lu= lw= cool=0 near=0
		  while sleep 1; do
			kill -0 $$ 2>/dev/null || exit 0
			# A missing MemAvailable on old kernels is unknown. Keep the
			# sustained stall/swap path but skip the immediate low-RAM kill.
			a=0 known=0
			while read -r k v _; do
				[ "$k" = MemAvailable: ] || continue
				case "$v" in ''|*[!0-9]*) break ;; esac
				a=$((v / 1024)) known=1
				break
			done < /proc/meminfo
			f=; while read -r k _ _ _ t; do [ "$k" = full ] && f=${t#total=}; done < /proc/pressure/memory
			w=; while read -r k v; do [ "$k" = pswpin ] && { w=$v; break; }; done < /proc/vmstat
			read -r u _ < /proc/uptime; u=${u%.*}${u#*.}   # centiseconds
			s=0 sw=0
			if [ -n "$lu" ] && [ "$u" -gt "$lu" ]; then
				[ -n "$f" ] && [ -n "$lf" ] && s=$(( (f - lf) / ((u - lu) * 100) ))   # % of the time stalled
				[ -n "$w" ] && [ -n "$lw" ] && sw=$(( (w - lw) * 100 / (u - lu) ))   # pages swapped in per second
			fi
			lf=$f lw=$w lu=$u
			if [ "$a" -lt $GHI ] && { [ "$s" -ge $GST ] || [ "$sw" -ge $GSW ]; }; then n=$((n + 1)); else n=0; fi
			[ $near -gt 0 ] && near=$((near - 1))
			if [ $near = 0 ] && { [ "$s" -ge 10 ] || [ "$sw" -ge 4000 ]; }; then
				echo "$(date '+%F %T') near: MemAvailable $a MB (known=$known), stall $s%, swap-in $sw pages/s" >> "$T/guard.log"; near=5
				[ "$(wc -l < "$T/guard.log")" -gt 400 ] && { tail -n 200 "$T/guard.log" > "$T/guard.tmp"; mv -f "$T/guard.tmp" "$T/guard.log"; }
			fi
			[ $cool -gt 0 ] && { cool=$((cool - 1)); continue; }
			{ [ "$known" = 1 ] && [ "$a" -lt $GMB ]; } || [ $n -ge 4 ] || continue
			big= bk=0 hid= hk=0
			for c in /proc/[0-9]*; do
				[ "$c/exe" -ef "$B/chrome" ] || continue
				grep -q -- '--type=renderer' "$c/cmdline" 2>/dev/null || continue
				grep -q -- '--extension-process' "$c/cmdline" 2>/dev/null && continue   # pages only, not TV Tools or other extensions
				# KB of its own, in RAM and swap. The program itself is shared with the other processes and stays.
				m=0 h=0 r=0 o=0
				read -r _ m h _ < "$c/statm"; while read -r k v _; do [ "$k" = VmSwap: ] && { r=$v; break; }; done < "$c/status"
				r=$((r + (m - h) * 4)); read -r o < "$c/oom_score_adj"
				[ "$r" -gt "$bk" ] && { bk=$r; big=${c#/proc/}; }
				[ "$o" -gt 300 ] && [ "$r" -gt "$hk" ] && { hk=$r; hid=${c#/proc/}; }
			done
			[ -n "$big" ] || continue
			w=page cool=10
			[ "$hk" -ge 20480 ] && { big=$hid bk=$hk w="background page" cool=3; }
			kill -9 "$big" 2>/dev/null
			echo "$(date '+%F %T') killed $w, renderer $big ($((bk / 1024)) MB of its own in RAM and swap): MemAvailable $a MB (known=$known), stall $s%, swap-in $sw pages/s, $n s" >> "$T/guard.log"
			n=0
		  done ) </dev/null >/dev/null 2>&1 &
	fi
	# Hardware video (patch 0023): the launcher exports CN_MEDIA_SOCK when LG's NDL is usable. The built-in TV Tools
	# extension reads hw.json: its "Auto" video limit is any codec up to 1080p60 with hardware decoding, H.264 up to
	# 720p30 without. The installed ext/ is read-only, so TV Tools runs from a copy in the data folder (refreshed when the
	# app version changes); the manifest "key" keeps its extension id.
	EXT=$S/ext/tvtools
	# Memory profile (TV Tools' setting). Full: Chrome's New Tab page. Medium: TV Tools' New Tab page, which needs two
	# renderers less (about 45 MB), and patch 0079's cleanup after leaving a large page. Saver: Medium plus TV Tools' page
	# tweaks, an earlier cache trim (CN_MEM_PURGE_MB) and tab unloading after 10 minutes. Auto starts from the TV's total
	# memory and moves to a lighter profile after two starts in a row with less free memory than the profile needs, never
	# back by itself; choosing Auto again in TV Tools (a new memReset ID) starts over. webOS closes apps below 120 MB free; a
	# start costs about 125 MB with Chrome's New Tab page and 80 MB with TV Tools'. The state is in $S/memprofile.
	# media.opts "memprofile=full|medium|saver" (tests).
	# TV Tools' settings, from the newest storage file that has them (readable in .ldb tables only with patch 0071): one per
	# line in $TVS, the newest first. A .log keeps writes in order, a table sorts versions of a key newest first.
	TVS=$NL f=
	IFS=$NL; set -f
	for l in $FOUND; do case "$l" in "$LX/"*':"memProfile":'*|"$LX/"*':"lite":'*)
		g=${l#"$LX/"}; g=$LX/${g%%:*}
		if [ -z "$f" ] || [ "$g" -nt "$f" ]; then f=$g; fi ;;
	esac; done
	[ -z "$f" ] || for l in $FOUND; do case "$l" in "$f:"*)
		case "$f" in *.ldb) TVS=$TVS${l#"$f:"}$NL ;; *) TVS=$NL${l#"$f:"}$TVS ;; esac ;;
	esac; done
	unset IFS; set +f
	tvs() { # $V = the newest value saved for the key $1, without quotes, or nothing
		V=; case "$TVS" in *"$NL\"$1\":"*) V=${TVS#*"$NL\"$1\":"}; V=${V%%"$NL"*}; V=${V#\"}; V=${V%\"} ;; esac
	}
	tvs memProfile; SET=$V
	if [ -z "$SET" ]; then   # settings saved before TV Tools 2.7.0: Lite mode On = Saver, Off = Full
		tvs lite; case "$V" in on|true) SET=saver ;; off) SET=full ;; *) SET=auto ;; esac
	fi
	TOTAL=0; FREE=
	while read -r k v _; do case "$k" in MemTotal:) TOTAL=$((v / 1024)) ;; MemAvailable:) FREE=$((v / 1024)) ;; esac
	done < /proc/meminfo
	MP=$S/memprofile
	pname() { case "$1" in 0) NAME=full ;; 1) NAME=medium ;; *) NAME=saver ;; esac; }
	need() { case "$1" in 0) NEED=300 ;; 1) NEED=220 ;; *) NEED=0 ;; esac; }   # MB free a start needs
	BASE=2; [ "$TOTAL" -ge 1000 ] && BASE=1; [ "$TOTAL" -ge 1700 ] && BASE=0
	LVL=-1 WHY= LOW= RESET= MSET= MOLD=
	while read -r l || [ -n "$l" ]; do
		MOLD=$MOLD$l$NL
		case "$l" in
		level=full) LVL=0 ;; level=medium) LVL=1 ;; level=saver) LVL=2 ;;
		why=*) WHY=${l#why=} ;; low=*) LOW=${l#low=} ;; reset=*) RESET=${l#reset=} ;; set=*) MSET=${l#set=} ;;
		esac
	done 2>/dev/null < "$MP"
	[ "$LOW" = 1 ] || LOW=0
	if [ "$SET" = auto ]; then
		# Every explicit Auto selection has its own ID, even while Auto is
		# selected. Store the consumed ID with the level in one atomic rename.
		# Keep it across unrelated saves and if the setting cannot be read.
		tvs memReset; REQUEST=$V
		if [ "$LVL" -lt "$BASE" ] || [ "$MSET" != auto ] ||
		   [ "$WHY" = "the last start was closed for memory" ] ||
		   { [ -n "$REQUEST" ] && [ "$REQUEST" != "$RESET" ]; }; then
			LVL=$BASE WHY="$TOTAL MB RAM" LOW=0
		fi
		[ -z "$REQUEST" ] || RESET=$REQUEST
		need "$LVL"
		if [ "${CN_LOADER_RETRY:-}" = 1 ]; then
			: # The previous attempt already counted this launch.
		elif [ -n "$FREE" ] && [ "$LVL" -lt 2 ] && [ "$FREE" -lt $NEED ]; then
			LOW=$((LOW + 1))
			if [ $LOW -ge 2 ]; then
				need 1; t=1; [ "$FREE" -lt $NEED ] && t=2; [ $t -le $LVL ] && t=$((LVL + 1))
				LVL=$t WHY="$FREE MB free at start" LOW=0
			fi
		else
			LOW=0
		fi
		pname $LVL; PROFILE=$NAME
	else
		PROFILE=$SET
		LVL=$BASE WHY="$TOTAL MB RAM" LOW=0
	fi
	pname $LVL
	MNEW="level=$NAME${NL}why=$WHY${NL}low=$LOW${NL}reset=$RESET${NL}set=$SET"
	[ "$MOLD" = "$MNEW$NL" ] || { echo "$MNEW" 2>/dev/null > "$MP.tmp" && mv -f "$MP.tmp" "$MP"; }	# spares the flash
	[ "$SET" = auto ] || WHY="set in TV Tools"
	optval memprofile= a-z
	case "$V" in full|medium|saver) PROFILE=$V WHY="media.opts" ;; esac
	SAVER=; [ "$PROFILE" = saver ] && SAVER=1
	echo "profile $PROFILE ($WHY; setting $SET, $TOTAL MB RAM, ${FREE:-unknown} MB free at start)" > "$T/profile.txt"
	unset CN_LOADER_RETRY
	# Native Memory Saver (Chromium 159 MemorySaverMemoryCoordinatorPolicy): on Medium and Saver, default
	# performance_tuning.high_efficiency_mode to enabled + aggressive (25% cap on stateful caches; background tab
	# discard stays at 2 hours). Existing user choices in Local State are preserved.
	PT=	# what performance_tuning gets
	[ "$PROFILE" = full ] || case "$LF" in
	*'"high_efficiency_mode"'*) ;;
	*) PT='"high_efficiency_mode":{"state":2,"aggressiveness":2},' ;;
	esac
	# Performance issue alerts are off until they are turned on in Settings: "Fix the tab slowing your browser" opens over
	# the page and takes the remote's focus, and on a TV almost any page counts as slow.
	case "$LF" in
	*'"intervention_notification":{'*'"enabled":'*) ;;
	*'"intervention_notification":{'*)
		edit "$LS" '1s/"intervention_notification":{/&"enabled":false,/; 1s/"enabled":false,}/"enabled":false}/' ;;
	*) PT=$PT'"intervention_notification":{"enabled":false},' ;;
	esac
	if [ -z "$PT" ]; then :
	elif [ ! -s "$LS" ]; then echo '{"performance_tuning":{'"${PT%,}"'}}' > "$LS"
	else
		case "$LF" in
		*'"performance_tuning":{'*) edit "$LS" '1s/"performance_tuning":{/&'"$PT"'/' ;;
		*) edit "$LS" '1s/^{/{"performance_tuning":{'"${PT%,}"'},/' ;;
		esac
	fi
	# Full uses Chrome's New Tab page (also with media.opts "newtab=classic" or "ntpbar=on").
	CLASSIC=; [ "$PROFILE" = full ] && CLASSIC=classic
	{ opt newtab=classic || opt ntpbar=on; } && CLASSIC=classic
	# Chrome keeps the last New Tab override after the unpacked manifest changes: remove TV Tools' (and only that)
	# for Chrome's page.
	if [ -n "$CLASSIC" ] && case "$PF" in *'"newtab":[{'*) true ;; *) false ;; esac; then
		edit "$P" 's|"chrome_url_overrides":{"newtab":\[{"active":true,"entry":"chrome-extension://'"$TVT"'/home\.html"}\]}|"chrome_url_overrides":{"newtab":[]}|g'
	fi
	# refreshed when the app version changes or the shipped extension differs from the copy (e.g. a patched ext/)
	json_of "$D/appinfo.json" version
	X=$(ls -lnR "$D/ext/tvtools" 2>/dev/null)   # sizes and times (no md5sum in the jail)
	VX="$V,$CLASSIC$NL$X" r=
	while read -r l; do r=$r$l$NL; done 2>/dev/null < "$S/ext/.version"
	if [ "$r" != "$VX$NL" ] || [ ! -f "$EXT/manifest.json" ]; then
		rm -rf "$S/ext" && mkdir -p "$S/ext" && cp -R "$D/ext/tvtools" "$EXT" &&
			{ [ -z "$CLASSIC" ] || sed -i '/"chrome_url_overrides":/d' "$EXT/manifest.json"; } &&
			echo "$VX" > "$S/ext/.version" ||
			EXT=$D/ext/tvtools
	fi
	# Free memory for TV Tools: its "Unload background tabs" Auto unloads the least recently used background tab
	# below 100 MB available. Chrome's extension API (system.memory) reports MemFree + Cached on Linux, about 1 GB on a
	# 1.2 GB TV that has 150 MB available, so this loop writes MemAvailable every 5 s to $T/mem.json (RAM, written to a
	# temporary file and renamed), and $EXT/mem.json links to it.
	[ -e "$T/mem.json" ] || echo "{\"availMB\": ${FREE:-0}}" > "$T/mem.json"
	[ "$EXT/mem.json" -ef "$T/mem.json" ] || ln -sf "$T/mem.json" "$EXT/mem.json" 2>/dev/null
	( while sleep 5; do
		kill -0 $$ 2>/dev/null || exit 0
		a=0; while read -r k v _; do [ "$k" = MemAvailable: ] && { a=$((v / 1024)); break; }; done < /proc/meminfo
		echo "{\"availMB\": $a}" > "$T/mem.json.tmp" && mv -f "$T/mem.json.tmp" "$T/mem.json"
	  done ) </dev/null >/dev/null 2>&1 &
	# Chromium 159 Wayland accepts ANGLE backends only. Use the TV's GLES driver through ANGLE.
	# Keep forced acceleration out of the software path (failed probe, crash fallback or gpu=off).
	GPU_FLAGS=--disable-gpu
	if [ "$CN_GPU" = on ]; then
		GPU_FLAGS="--use-gl=angle --use-angle=gles --use-cmd-decoder=validating --ignore-gpu-blocklist --enable-gpu-rasterization"
		# The driver refuses EGL images of a video's single planes (cnrun's GPU probe): white video with sound without this.
		[ "$CN_PLANE_IMAGES" = no ] && GPU_FLAGS="$GPU_FLAGS --disable-gpu-memory-buffer-video-frames"
	fi
	# WebGPU is off by default (see above); media.opts "webgpu=on" turns it on.
	WEBGPU_OFF=,WebGPUService,WebGPUBlobCache
	has webgpu=on && WEBGPU_OFF=
	# Omnibox for a TV, opt-in with media.opts "omnibox=lite": the screen follows a key sooner.
	# Fewer autocomplete providers (no calculator, @bookmarks/@history/@tabs or recently closed tabs; HistoryFuzzy stays,
	# typo matching over history costs nothing measurable), 5 rows, suggest requests after a 400 ms pause, and no ML
	# scoring, AI Mode or preconnect. Without it the omnibox is Chrome's own.
	OMNI_OFF= OMNI_ON= OMNI_TRIAL=
	if has omnibox=lite; then
		OMNI_OFF=,OmniboxDynamicMaxAutocomplete,OmniboxRichAutocompletion,MlUrlScoring,UrlScoringModel,MlUrlScoreCaching,PreconnectNonSearchOmniboxSuggestions
		OMNI_ON=,OmniboxUIExperimentMaxAutocompleteMatches:UIMaxAutocompleteMatches/5
		OMNI_TRIAL="--force-fieldtrials=OmniboxBundledExperimentV1/TV/ --force-fieldtrial-params=OmniboxBundledExperimentV1.TV:DisableProviders/201221632/SuggestPollingDelayMs/400/MeasureSuggestPollingDelayFromLastKeystroke/true"
	fi
	# Launch parameters arrive as one JSON argument, e.g. {"target": "https://...", "fullscreen": true} (LG's own browser
	# reads "target"). Only http(s) targets are opened; "fullscreen": true adds --start-fullscreen.
	URL= FULL=
	case "$1" in
	\{*)
		case "$1" in *'"target"'*)	# the text after the last "target":
			u=${1##*'"target"'}; u=${u#"${u%%[![:space:]]*}"}
			case "$u" in :*) u=${u#:}; u=${u#"${u%%[![:space:]]*}"} ;; *) u= ;; esac
			case "$u" in '"'*'"'*) URL=${u#?}; URL=${URL%%\"*} ;; esac
			while case "$URL" in *'\/'*) true ;; *) false ;; esac; do URL=${URL%%'\/'*}/${URL#*'\/'}; done ;;
		esac
		case "$URL" in http://*|https://*) ;; *) URL= ;; esac
		case "$1" in *'"fullscreen"'*)
			u=${1##*'"fullscreen"'}; u=${u#"${u%%[![:space:]]*}"}
			case "$u" in :*) u=${u#:}; u=${u#"${u%%[![:space:]]*}"}; case "$u" in true*) FULL=--start-fullscreen ;; esac ;; esac ;;
		esac
		shift ;;
	esac
	[ -n "$URL" ] || URL=$MOVED_URL
	# Last log on flash, so logs survive a forced restart and users without root can read them: a memory line
	# (MemAvailable, SwapFree, RSS of all chrome processes) once a minute in RAM ($T/mem.txt); every 5 minutes and when
	# the browser ends, the tail of browser.log, media.log and mem.txt go to $S/lastlog. Each start moves the previous
	# session's copy to $S/lastlog.prev.
	CL=$S/lastlog
	if [ "$S" != "$T" ]; then
		( rm -rf "$CL.prev"; [ -d "$CL" ] && mv "$CL" "$CL.prev"; mkdir -p "$CL"
		  save() {
			tail -n 400 "$T/browser.log" > "$CL/browser.log" 2>/dev/null; cp -f "$T/media.log" "$CL/media.log" 2>/dev/null
			cp -f "$T/mem.txt" "$CL/mem.txt" 2>/dev/null; cp -f "$T/guard.log" "$CL/guard.log" 2>/dev/null; cp -f "$T/session.txt" "$CL/session.txt" 2>/dev/null; cp -f "$T/country.txt" "$CL/country.txt" 2>/dev/null; cp -f "$T/profile.txt" "$CL/profile.txt" 2>/dev/null
		  }
		  rm -f "$T/mem.txt"; true 2>/dev/null > "$T/mem.txt"; m=0
		  while sleep 60; do
			kill -0 $$ 2>/dev/null || break
			rss=0
			for c in /proc/[0-9]*; do
				[ "$c/exe" -ef "$B/chrome" ] || continue
				while read -r k v _; do [ "$k" = VmRSS: ] && rss=$((rss + v)); done < "$c/status"
			done
			echo "$(date '+%F %T') chrome_rss_kb=$rss $(awk '/^(MemAvailable|SwapFree):/{printf "%s%s ", $1, $2}' /proc/meminfo)" >> "$T/mem.txt"
			[ "$(wc -l < "$T/mem.txt")" -gt 1500 ] && { tail -n 1000 "$T/mem.txt" > "$T/mem.tmp"; mv -f "$T/mem.tmp" "$T/mem.txt"; }
			m=$((m + 1)); [ $((m % 5)) -eq 0 ] && save
		  done
		  echo "$(date '+%F %T') browser ended" >> "$T/mem.txt"; save ) </dev/null >/dev/null 2>&1 &
	fi
	# webOS 4 (CN_NDL_API=old, NDL API 1): the hardware decoder takes only H.264, so "h264": true makes TV Tools offer
	# sites only H.264 (Auto = 1080p30); VP9/AV1 in software would run a small TV out of memory. After a failed API 1
	# call the launcher writes "bad" to $T/hw.state, and TV Tools gets hardware false (H.264 720p30).
	HW=false; H264=false; [ -n "$CN_MEDIA_SOCK" ] && HW=true
	if [ "$CN_NDL_API" = old ]; then
		H264=true; line1 "$T/hw.state"; case "$L1" in bad*) HW=false ;; esac
	fi
	# TV Tools' page tweaks (no animations, lazy images, no muted autoplay) are part of Saver: "lowmem" in hw.json. V8
	# settings for pages go in as V8Flag_ features (gin/v8_initializer.cc), because --js-flags stays in the browser process;
	# --lite-mode is no option, it removes WebAssembly. media.opts "js=lite": the tweaks and no optimizing compilers,
	# "js=full": neither, "v8flags=V8Flag_a,V8Flag_b:V8FlagParam/20" adds features (tests).
	LOWMEM=false; [ -n "$SAVER" ] && LOWMEM=true
	has js=lite && LOWMEM=true
	has js=full && LOWMEM=false
	V8F=; has js=lite && V8F=",V8Flag_disable_optimizing_compilers"
	optval v8flags= 'A-Za-z0-9_:/,'; [ -n "$V" ] && V8F="$V8F,$V"
	# WebAssembly memory (patch 0103): a request of more than 96 MB is refused when it is more than 120% of the memory
	# available at that moment, so that one page can't fill the TV's memory within seconds. The page gets an error it can
	# handle. media.opts "wasmfree=<percent>", "wasmfree=0" = no check.
	optval wasmfree= 0-9
	export CN_WASM_FREE_PERCENT=${V:-120}
	# Screen saver: the launcher's guard reads $T/keepscreen.json. It starts with the setting saved by TV Tools, which
	# changes it through the launcher, its native messaging host (cnrun.c tvtools_host), while the browser runs and reads it
	# back through $EXT/keepscreen.json.
	KEEP=false; tvs screenSaver; [ "$V" = off ] && KEEP=true
	echo "{\"keepScreenOn\": $KEEP}" > "$T/keepscreen.json"
	[ "$EXT/keepscreen.json" -ef "$T/keepscreen.json" ] || ln -sf "$T/keepscreen.json" "$EXT/keepscreen.json" 2>/dev/null
	# Chrome looks for native messaging hosts in <user data dir>/NativeMessagingHosts.
	NMH=$S/profile/NativeMessagingHosts
	NMJ="{\"name\": \"io.github.sarahahzub.tvtools\", \"description\": \"TV Tools: the app's launcher (screen saver setting)\", \"path\": \"$D/bin/run\", \"type\": \"stdio\", \"allowed_origins\": [\"chrome-extension://$TVT/\"]}"
	[ -d "$NMH" ] || mkdir -p "$NMH" 2>/dev/null
	line1 "$NMH/io.github.sarahahzub.tvtools.json"
	[ "$L1" = "$NMJ" ] || echo "$NMJ" 2>/dev/null > "$NMH/io.github.sarahahzub.tvtools.json"
	HWJ="{\"hardware\": $HW, \"h264\": $H264, \"lowmem\": $LOWMEM, \"profile\": \"$PROFILE\", \"why\": \"$WHY\"}"
	# A failure during this session: switch hw.json to software too (TV Tools reads it when its worker starts again).
	# $$ becomes Chrome's pid after the exec below, so the watcher ends with Chrome.
	if [ "$CN_NDL_API" = old ] && [ "$HW" = true ]; then
		( while sleep 5; do
			kill -0 $$ 2>/dev/null || exit 0
			grep -q '^bad' "$T/hw.state" 2>/dev/null && { echo '{"hardware": false, "h264": true}' > "$EXT/hw.json"; exit 0; }
		done ) </dev/null >/dev/null 2>&1 &
	fi
	# NSS ships in <app>/lib (webOS 4 has none). Say so in start-check.log when it is missing (the exec below truncates
	# browser.log).
	[ ! -e "$T/start-check.log" ] || rm -f "$T/start-check.log"
	if [ ! -f "$D/lib/libnss3.so" ] && [ ! -f /usr/lib/libnss3.so ]; then
		echo "libnss3.so not found in $D/lib or /usr/lib" > "$T/start-check.log"
	fi
	# chrome has no RUNPATH, so the shipped NSS/NSPR is found through LD_LIBRARY_PATH. It comes first on every TV: one
	# tested set (libnss3 dlopens libsoftokn3/libfreebl3 from its own folder) instead of the TV's own, which differs per
	# model.
	[ -f "$D/lib/libnss3.so" ] && export LD_LIBRARY_PATH="$D/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
	# D-Bus, Wayland, udev and xkbcommon for TVs before webOS 4.4 (the launcher checks), in a package made for them too.
	[ -n "$CN_OLD_TV" ] && [ -d "$D/lib/old-tv" ] && export LD_LIBRARY_PATH="$D/lib/old-tv${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
	# Sound Chrome plays itself (WebRTC, WebAudio, page audio) goes to the TV's system PulseAudio; libpulse would look
	# in $XDG_RUNTIME_DIR/pulse and find nothing. Hardware video has its own audio path.
	if [ -S /var/run/pulse/native ]; then
		[ -d "$T/pulse" ] || mkdir -p "$T/pulse"
		export PULSE_SERVER=unix:/var/run/pulse/native PULSE_RUNTIME_PATH=$T/pulse
	fi
	# Search engines (see the country call at the top): this start's answer if it is there, else the one kept from the
	# last start; with neither (the first start), wait for the answer up to 2 s.
	cc_of "$CQ"; CC_FROM="settings service"
	[ -n "$CC" ] || { line1 "$S/country"; case "$L1" in [A-Z][A-Z]) CC=$L1 ;; esac; CC_FROM="kept from the last start"; }
	if [ -z "$CC" ]; then
		n=0 st=0.1; sleep $st 2>/dev/null || st=1
		while [ -z "$CC" ] && [ $n -lt 20 ] && ! grep -q '"returnValue"' "$CQ" 2>/dev/null; do
			sleep $st; n=$((n + 1)); [ "$st" = 1 ] && n=$((n + 9))
		done
		cc_of "$CQ"; CC_FROM="settings service, waited"
	fi
	# No country (webOS 4.4 refuses the call from apps): the US list (Google, DuckDuckGo, Brave, Bing, Ecosia) instead of
	# Chrome's list for an unknown country (Google, Bing, Yahoo). Every list with DuckDuckGo and Brave is a country's;
	# the US is outside the EEA, so Chrome shows no search engine choice screen.
	[ -n "$CC" ] || { CC=US; CC_FROM="the TV gives no country: the US list, $(tr -d '\n' < "$CQ" 2>/dev/null | cut -c1-120)"; }
	COUNTRY=--search-engine-choice-country=$CC
	echo "country $CC ($CC_FROM)" > "$T/country.txt"
	# HDR (patch 0077): CN_TV_HDR=1 makes pages see an HDR screen ("(dynamic-range: high)") and VP9 profile 2 (10-bit,
	# YouTube's HDR) as supported; the video then plays on LG's decoder, which the launcher tells about the HDR
	# (setHdrInfo). Only on HDR models, and only where the launcher can do that ($CN_MEDIA_HDR). media.opts "hdr=on"
	# turns it on without asking the TV (tests), "hdr=off" turns it and the launcher's part off.
	CN_TV_HDR=0
	if has hdr=off; then
		HDR_FROM="media.opts hdr=off"
	elif has hdr=on && [ "$CN_NDL_API" = new ]; then
		CN_TV_HDR=1 HDR_FROM="media.opts hdr=on"
	elif [ "$CN_MEDIA_HDR" != 1 ]; then
		HDR_FROM="the launcher can't pass HDR on here (webOS 4, no hardware video, or no setHdrInfo)"
	else
		hdr_of "$HQ"; TVHDR=$V HDR_FROM="config service"
		[ -n "$TVHDR" ] || { line1 "$S/tvhdr"; case "$L1" in true|false) TVHDR=$L1 ;; esac; HDR_FROM="kept from the last start"; }
		if [ -z "$TVHDR" ]; then
			n=0 st=0.1; sleep $st 2>/dev/null || st=1
			while [ -z "$TVHDR" ] && [ $n -lt 20 ] && ! grep -q '"returnValue"' "$HQ" 2>/dev/null; do
				sleep $st; n=$((n + 1)); [ "$st" = 1 ] && n=$((n + 9))
				hdr_of "$HQ"; TVHDR=$V
			done
			HDR_FROM="config service, waited"
		fi
		[ "$TVHDR" = true ] && CN_TV_HDR=1
		[ -n "$TVHDR" ] || HDR_FROM="no answer: $(tr -d '\n' < "$HQ" 2>/dev/null | cut -c1-120)"
	fi
	export CN_TV_HDR
	# Dolby Vision (patch 0087, experimental): CN_TV_DOVI=1 makes pages see Dolby Vision (profiles 5 and 8) as supported
	# and the launcher name the profile to LG's player. Only on TVs that support Dolby Vision themselves (the config
	# service's tv.config.supportDolbyHDRContents), and only with "Dolby Vision" on in TV Tools (off by default); else
	# profile 8 plays as HDR10/HLG and profile 5 counts as unsupported. media.opts "dovi=on" / "dovi=off" for tests.
	CN_TV_DOVI=0
	dovi_of "$DQ"; TVDV=$V
	[ -n "$TVDV" ] || { line1 "$S/tvdovi"; case "$L1" in true|false) TVDV=$L1 ;; esac; }
	tvs dolbyVision
	if has dovi=off; then
		DV_FROM="media.opts dovi=off"
	elif [ "$CN_TV_HDR" != 1 ]; then
		DV_FROM="HDR is off"
	elif has dovi=on; then
		CN_TV_DOVI=1 DV_FROM="media.opts dovi=on"
	elif [ "$V" != on ]; then
		DV_FROM="off in TV Tools; the TV supports it: ${TVDV:-not known yet}"
	else
		n=0 st=0.1; [ -n "$TVDV" ] || sleep $st 2>/dev/null || st=1
		while [ -z "$TVDV" ] && [ $n -lt 20 ]; do
			sleep $st; n=$((n + 1)); [ "$st" = 1 ] && n=$((n + 9))
			dovi_of "$DQ"; TVDV=$V
		done
		[ "$TVDV" = true ] && CN_TV_DOVI=1
		DV_FROM="on in TV Tools; the TV supports it: ${TVDV:-no answer}"
	fi
	# for TV Tools' settings page (written here, before Chrome starts, because the answer above may have been waited for)
	[ -n "$TVDV" ] && HWJ="${HWJ%\}}, \"dovi\": $TVDV}"
	line1 "$EXT/hw.json"
	[ "$L1" = "$HWJ" ] || echo "$HWJ" 2>/dev/null > "$EXT/hw.json"
	export CN_TV_DOVI
	echo "hdr $CN_TV_HDR ($HDR_FROM)
dolby vision $CN_TV_DOVI ($DV_FROM)" > "$T/hdr.txt"
	# Screen saver: patch 0049 writes the number of playing media sessions to $CN_PLAYSTATE_FILE; the launcher's screen
	# saver guard answers webOS's screen saver requests from it.
	# Patch 0079 (Medium/Saver): 3 s after leaving a page with a large script heap, V8 is asked to start freeing it
	# (incremental, never during playback). media.opts "navtrim=on" / "navtrim=off".
	# Patch 0080 (every profile): the browser reads $EXT/mem.json and wakes TV Tools' worker for its memory check only
	# below 100 MB free. media.opts "maintenance=classic" wakes it every 30 s.
	unset CN_WEBOS_NAV_RECLAIM CN_TVTOOLS_MEMORY
	NAV=; [ "$PROFILE" != full ] && NAV=1
	opt navtrim=on && NAV=1
	opt navtrim=off && NAV=
	[ -n "$NAV" ] && export CN_WEBOS_NAV_RECLAIM=1
	# Patch 0079 (every profile): 5 s after a page has loaded, V8 is asked the same gentle way to free the garbage of
	# loading it. media.opts "settle=off" turns it off.
	unset CN_WEBOS_SETTLE_RECLAIM
	opt settle=off || export CN_WEBOS_SETTLE_RECLAIM=1
	# Patch 0091: the browser forks the process its pages come from before doing
	# anything else, so both share 6 MB of tables (not with zygote=off).
	unset CN_WEBOS_EARLY_ZYGOTE CN_WEBOS_NO_HISTOGRAMS
	opt fork=off || export CN_WEBOS_EARLY_ZYGOTE=1
	# Patch 0093: do not collect usage statistics nobody receives.
	opt stats=on || export CN_WEBOS_NO_HISTOGRAMS=1
	# No crash files: they are never sent, and writing them needs two more
	# processes from the first second on. media.opts "crashdumps=on" keeps them
	# (data/profile/Crash Reports).
	CRASHPAD=--disable-crashpad-for-testing
	opt crashdumps=on && CRASHPAD=
	# Patch 0095: when a page process has more than this many MB of its
	# own, the next site gets a new one, and the old one ends with everything the
	# sites left in it. Below that the process stays: going back to a page is
	# faster in a process that has shown it before. Two page processes at most.
	# media.opts "fresh=off" keeps one process for all, "fresh=N" sets the limit.
	CN_WEBOS_FRESH_PROCESS=32 PAGES=2
	v=; case "$OPTS" in *"${NL}fresh="*) v=${OPTS##*"${NL}fresh="}; v=${v%%"$NL"*} ;; esac
	case "$v" in off) CN_WEBOS_FRESH_PROCESS= PAGES=1 ;; ''|*[!0-9]*) ;; *) CN_WEBOS_FRESH_PROCESS=$v ;; esac
	if [ -n "$CN_WEBOS_FRESH_PROCESS" ]; then export CN_WEBOS_FRESH_PROCESS; else unset CN_WEBOS_FRESH_PROCESS; fi
	# LessAggressiveParkableString (patch 0092): compress the large texts (scripts, styles) of the page on screen too.
	# CacheSharingForPervasiveResources and NavigationPredictor only cost memory here: a list of shared-script patterns
	# checked on every request, and measurements of every link for a prediction that is off on desktop builds.
	LEAN_OFF=,QuicUseReadMultiple,CacheSharingForPervasiveResources,NavigationPredictor,LessAggressiveParkableString
	opt strings=off && LEAN_OFF=,QuicUseReadMultiple,CacheSharingForPervasiveResources,NavigationPredictor
	# For a 30 fps video decoded in software Chromium gives the page only every second screen refresh, sometimes the wrong
	# one, and about 5 % of the frames are never shown. With every refresh offered the video picks the right one itself.
	# media.opts "vthrottle=on" brings the skipping back.
	VTHR_OFF=,OnBeginFrameThrottleVideo
	opt vthrottle=on && VTHR_OFF=
	# Decoded pictures that nothing draws any more stay in graphics memory, which on a TV is the same RAM, for up to a
	# minute: a desktop build allows 192 MB of them, whatever the device. With 8 MB a long news page needs about 90 MB
	# less after scrolling, and scrolling back is as smooth as before. media.opts "pictures=off": Chromium's own limit.
	PICS=--force-gpu-mem-discardable-limit-mb=8
	opt pictures=off && PICS=
	# Drawn parts of a page that are far from the screen are freed when nothing has needed them for 8 s. Without this
	# they stay until the page has been still for 30 s. media.opts "tiles=off" turns it off.
	TILES=ReclaimOldPrepaintTiles:reclaim_delay_s/8,
	opt tiles=off && TILES=
	# JPEG XL off: its decoder takes seconds for a picture here, and sites that offer the format have AVIF or WebP too.
	# media.opts "jxl=on" brings it back.
	JXL_OFF=JXLImageFormat,
	opt jxl=on && JXL_OFF=
	opt maintenance=classic || export CN_TVTOOLS_MEMORY="$EXT/mem.json"
	export CN_PLAYSTATE_FILE=$T/playstate
	echo 0 > "$CN_PLAYSTATE_FILE"
	# Memory pressure (patch 0064): a 1.25 GB TV (580 MB of it reserved for video) runs Chrome at 40-90 MB free. With
	# the patch's defaults (critical < 100 MB) Chrome was at "critical" all the time and every 5 s did a full garbage
	# collection and cache purge in every renderer, which pulled swapped pages back in (thousands of pages a second)
	# and dropped buffered video. Here it reacts only when memory is really short.
	export CN_MEM_MODERATE_MB=${CN_MEM_MODERATE_MB:-50} CN_MEM_CRITICAL_MB=${CN_MEM_CRITICAL_MB:-20}
	# Saver: patch 0064's timed cache trim from 250 MB free instead of 200, so it starts well above webOS's 120 MB line.
	# The pressure levels stay: higher ones made Chrome purge all the time on a 1.25 GB TV (above).
	[ -n "$SAVER" ] && export CN_MEM_PURGE_MB=${CN_MEM_PURGE_MB:-250}
	# media.opts "mempressure=off" (tests): thresholds of 1 MB, so patch 0064 reports no pressure and purges nothing.
	has mempressure=off && export CN_MEM_MODERATE_MB=1 CN_MEM_CRITICAL_MB=1 CN_MEM_PURGE_MB=1
	# NetworkTimeServiceQuerying off: Chrome asked clients2.google.com for the time at every start (the TV keeps its
	# own clock). Patch 0059 stops the other background requests to Google.
	# AimEnabled, AllowAiModeMatches, OmniboxMiaZPS off: no "AI Mode" button or suggestions in the
	# address bar or the New Tab page's search box. AimEnabled is the switch the AI Mode eligibility check reads for
	# both. Google search itself stays as it is.
	# Patch 0078: the storage service on the browser's IO thread instead of its own process (every profile).
	# media.opts "storage=separate" keeps the separate process.
	# NtpOneGoogleBar off: Chrome's New Tab page without the Google bar, whose sign-in can't work without Google API
	# keys (an extra renderer). NtpFooter off with TV Tools' page: the footer starts a renderer even there. media.opts
	# "ntpbar=on" shows Chrome's page with both.
	STORAGE_FLAG=--webos-in-process-storage
	opt storage=separate && STORAGE_FLAG=
	NTP_OFF=,NtpOneGoogleBar
	[ -n "$CLASSIC" ] || NTP_OFF=$NTP_OFF,NtpFooter
	opt ntpbar=on && NTP_OFF=
	# Pages start as copies of one prepared process (Chrome's zygote) and share its 6 MB of relocated tables, instead of
	# each making its own. --no-unsandboxed-zygote: one such process is enough, everything here runs without the sandbox.
	# media.opts "zygote=off" starts every process from scratch.
	ZYGOTE=--no-unsandboxed-zygote
	opt zygote=off && ZYGOTE=--no-zygote
	# --disable-field-trial-config skips Chromium's testing-only study config
	# (which in 159 enables unlimited renderer PartitionAlloc quarantine with
	# zapping, Glic/ContextualTasks, DSE preloading, and a 100 MB Ganesh cache).
	# V8's Turbolev and Sparkplug+ compilers are therefore switched on by name.
	# So is the format of websites' data (local storage, IndexedDB): 1.1.x had it from that config. SQLite for new
	# data, and what is there stays in its format. Without this an update loses what sites had stored.
	SITE_DATA=,DomStorageSqliteNewDatabases:DomStorageSqliteNewDatabasesStage/UseSqliteForNewDatabases,IdbSqliteOnDiskRollout:stage/UseSqliteForNewStores
	# A log that can't be written (left by root, /tmp full) must not keep the browser from starting.
	BL=$T/browser.log
	[ ! -e "$BL" ] || [ -w "$BL" ] || rm -f "$BL"
	true 2>/dev/null >> "$BL" || BL=/dev/null
	exec "$B/chrome" \
		--load-extension="$EXT" $STORAGE_FLAG \
		--mse-video-buffer-size-limit-mb=40 --mse-audio-buffer-size-limit-mb=6 \
		--disable-field-trial-config --ozone-platform=wayland --no-sandbox $ZYGOTE $APPID_FLAGS \
		--user-data-dir="$S/profile" --disk-cache-dir="$S/cache" --disk-cache-size=33554432 \
		--enable-low-end-device-mode --disable-rgba-4444-textures --renderer-process-limit=$PAGES --process-per-site \
		--disable-dev-shm-usage --in-process-gpu --disable-site-isolation-trials \
		--isolate-origins=https://challenges.cloudflare.com \
		$GPU_FLAGS --disable-oop-rasterization \
		--enable-threaded-compositing --force-gpu-mem-available-mb=128 --gpu-program-cache-size-kb=2048 \
		--mem-pressure-gpu-cache-size-reduction-factor=4 $PICS \
		--disable-component-extensions-with-background-pages --disable-background-networking --num-raster-threads=1 \
		--enable-features=${TILES}NetworkServiceInProcess2,MemorySaverMemoryCoordinatorPolicy,V8Flag_turbolev,V8Flag_sparkplug_plus$V8F$SITE_DATA$OMNI_ON $OMNI_TRIAL \
		--disable-features=${JXL_OFF}Translate,OptimizationHints,MediaRouter,BackForwardCache,Vulkan,ContextualTasks,ContextualTasksContext,ContextualTasksSidePanel,PreloadTopChromeWebUI,Prewarm,Prerender2,NewTabPageTriggerForPrerender2,KeepDefaultSearchEngineRendererAlive,PartitionAllocLargeThreadCacheSize,SpareRendererForSitePerProcess,SpareRenderer,OptimizationGuideModelDownloading,IsolateOrigins,site-per-process,WebUIToolbar,WebUIToolbarWebView,WebUIToolbarInternalWebView,WebUIReloadButton,WebUILocationBar,AudioServiceOutOfProcess,WebUIOmniboxPopup,WebUIOmniboxAimPopup,WebUIOmniboxFullPopup,DisableLoadExtensionCommandLineSwitch,HardwareMediaKeyHandling,NetworkTimeServiceQuerying,AimEnabled,AllowAiModeMatches,OmniboxMiaZPS$NTP_OFF$OMNI_OFF$WEBGPU_OFF$LEAN_OFF$VTHR_OFF $SYNC_OFF \
		--js-flags="--max-old-space-size=192 --optimize-for-size" \
		--no-first-run --no-default-browser-check --disable-component-update --disable-breakpad $CRASHPAD \
		--password-store=basic --autoplay-policy=no-user-gesture-required \
		--enable-neva-ime --enable-spatial-navigation --hide-crash-restore-bubble --start-maximized --lang=en-US \
		--force-device-scale-factor=1.5 --window-size=1280,720 --window-position=0,0 \
		$FULL $COUNTRY $EXTRA "$@" ${URL:+"$URL"} > "$BL" 2>&1
fi
echo "browser/chrome is missing or not executable" > "$T/start-check.log"
exit 1
