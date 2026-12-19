#!/bin/sh
# Camera Linux side of the AirDrop menu (GFX100RF 1.14), run once per power-on by the app after it
# copied A:\FUJIMOD\AIRDROP\ into /tmp/ad. The steps are the ones the USB bring-up used
# (research/gfx100rf-114/wireless.md): tun, bcmdhd with the nexmon firmware, the Raspberry Pi 43455
# CLM with country KR so channel 149 tunes, monitor mode, OWL, then the window service.
# Each step writes one line to /tmp/ad/status; a failure writes "FAIL ..." there and removes
# /tmp/ad/running so the next start of the menu tries again. The menu shows the last line.
A=/tmp/ad
[ -e $A/running ] && exit 0
touch $A/running
say() { echo "$*" >$A/status; echo "$*"; }
fail() { say "FAIL $*"; rm -f $A/running; exit 1; }
# 50 ms waits: whole-second polls for wlan0 and awdl0 cost up to 2 s of the start (camera e39:
# wlan0 was up 0.4 s after the driver load).
if command -v usleep >/dev/null 2>&1; then nap() { usleep 50000; }; NAPS=600; else nap() { sleep 1; }; NAPS=30; fi
chmod +x $A/owl $A/adsend $A/mb
say "loading tun"
grep -q '^tun ' /proc/modules || insmod $A/tun.ko || [ -e /dev/net/tun ] || fail "tun.ko"
# The chip must not have seen the stock driver: a stock bcmdhd load and unload leaves the SDIO card
# removed (wireless.md, first nexmon load). The camera's own wireless functions load it.
if grep -q '^bcmdhd ' /proc/modules; then
    [ -e $A/nexmon ] || fail "camera Wi-Fi in use: power cycle"
else
    say "loading Wi-Fi"
    cp $A/nex.bin /etc/bm25/nex.bin && cp $A/rpi.clm /etc/bm25/rpi.clm || fail "copy firmware"
    sed -e s/ccode=XX/ccode=KR/ /etc/bm25/bm25.txt >/etc/bm25/nv.txt || fail "nvram"
    # Memory dump mode 2, read by the driver when it loads: after a trap in the chip's firmware
    # it dumps the chip's memory (its buffer and /tmp) and goes on. Without the file the mode is
    # 3, which ends in the driver's own BUG_ON and a dead kernel, and that froze the camera's UI in
    # its shell call (camera 2026-12-11, card-airdrop-e10). Mode 0 (no dump) kept the kernel up in
    # card-airdrop-e11; dhd_mem_dump has its one BUG behind "mode == 3".
    mkdir -p /installmedia && echo 2 >/installmedia/.memdump.info || fail "memdump mode"
    cd /etc/bm25
    insmod /lib/modules/4.9.92/extra/bcmdhd.ko firmware_path=/etc/bm25/nex.bin nvram_path=/etc/bm25/nv.txt \
        clm_path=/etc/bm25/rpi.clm iface_name=wlan0 disable_proptx=1 || fail "bcmdhd"
    touch $A/nexmon
fi
i=0
while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt $NAPS ]; do nap; i=$((i + 1)); done
[ -e /sys/class/net/wlan0 ] || fail "no wlan0"
# Nothing but OWL's injected frames may leave through wlan0. With IPv6 on, bringing the link up
# makes the kernel send its own multicast frames there (MLD reports, address checks, router
# solicitations). Those are not radiotap, so nexmon's hook hands them to the firmware's normal send
# path, which has no peer entry for them while unassociated. 추측 (2026-12-11): that is the queued
# packet with scb 0 the firmware trapped on in cards e10, e11 and e13, at a random time because it
# waits behind the injected frames.
echo 1 >/proc/sys/net/ipv6/conf/wlan0/disable_ipv6 || fail "wlan0 ipv6 off"
ip link set wlan0 arp off 2>/dev/null
ip link set wlan0 up
wl chanspec 149 >/dev/null 2>&1
wl monitor 2
[ "$(wl monitor)" = 2 ] || fail "monitor mode"
# One try per frame. The chip retries an injected unicast frame while it waits for an ACK; when the
# peer has left the channel those retries hold every frame behind them (camera 2026-12-11,
# card-airdrop-e21: the chip's transmit count stood still for 40 s). TCP resends what is lost.
# Camera 2026-12-11 (card-airdrop-e28, e29): with the fcrate2 firmware the queue no longer breaks,
# and one try per frame lost 1.6% of frames, which holds TCP to about 3 Mbit/s at 54 and at
# 65 Mbit/s alike. The chip's own limits are used again unless RETRY1=1.
if [ "${RETRY1:-1}" = 1 ]; then wl srl 1 >/dev/null 2>&1; wl lrl 1 >/dev/null 2>&1; fi
# TXGLOM=0 (set by the card builder, off by default): ask the driver not to bundle frames for the
# chip. nexmon's injection handles only the first frame of a bundle (camera 2026-12-11).
if [ "${TXGLOM:-}" = 0 ]; then wl bus:txglom 0 >/dev/null 2>&1 || dhd -i wlan0 bus:txglom 0 >/dev/null 2>&1; fi
echo "retry limits: $(wl srl 2>&1) $(wl lrl 2>&1) txglom: $(wl bus:txglom 2>&1 | head -n 1)" >$A/retry.txt
say "starting AWDL"
# -S intersect: advertise the master's sequence with every slot that is not on our channel blanked.
# The radio stays on 149 here, and with -S verbatim (card-airdrop-e12, camera 2026-12-11) frames went
# out in slots where the peer listens elsewhere: the upload crawled and stood at a quarter.
# The owl-rate build takes OWL_RATE (data frames, Mbps; OWL's fixed rate is 12). Held back until
# the chip's firmware stops trapping: card-airdrop-e13 trapped in its packet pool (epc 0x19cc1c).
# Camera e30..e35: TCP's retransmits equal the frames the host handed the chip that never went on
# air (host - (txallfrm - txretrans - txackfrm): 83/97, 70/73, 99/102, 395/384): the chip drops
# injected frames when its queue fills, and more with a larger window. 300 us between unicast
# frames keeps that queue near empty (one 54 Mbit/s frame and its ack take about 250 us).
# Faster data frames (owner, 2026-12-11): 80 MHz on 149 (the Mac's AWDL and its router sit on
# 149/80) and VHT MCS 5 (234 Mbit/s, 1 stream) through fcrate's rate byte 0x80|bw<<4|mcs. If the
# chip will not take 149/80, HT20 MCS 7 (0xc7, sent fine in card-airdrop-e29) instead.
# Data frame rate. card-airdrop-e39 at 149/80 VHT MCS 5: the Mac acked every frame, but the chip
# got out about 340 frames a second (e34 at 20 MHz: 1,180). The Mac's scan (2026-12-11 11:19) shows
# a network with its primary on 161, inside 149's 80 MHz block: an 80 MHz send waits for it. The
# 40 MHz block 149+153 has none. 149/40 with VHT40 MCS 7 (150 Mbit/s, rate byte 0x80|1<<4|7);
# WIDTH=80 or 20 picks the others. If the chip refuses the width, legacy 54 as before.
case "${WIDTH:-40}" in
    80) CSW=149/80 RAW=${RAW80:-0xa5} ;;
    40) CSW=149/40 RAW=${RAW40:-0x97} ;;
    *)  CSW=149 RAW=${RAW20:-0xc7} ;;
esac
wl chanspec $CSW >/dev/null 2>&1
CS=$(wl chanspec 2>/dev/null)
case "$CSW" in 149) ;; *) case "$CS" in "$CSW"*|149l*|151/40*|155/80*) ;; *) wl chanspec 149 >/dev/null 2>&1; RAW= ;; esac ;; esac
# Back-to-back frames inside one channel access where the firmware allows it (nexmon thread).
wl frameburst 1 >/dev/null 2>&1
echo "chanspec $CS rate byte ${RAW:-legacy} frameburst $(wl frameburst 2>&1)" >>$A/retry.txt
# NEX.BIN maps the raw VHT/HT rate byte (0x80|bw<<4|mcs / 0xc0|bw<<4|mcs) in inject_frame.
[ -n "$RAW" ] && [ "${USERAW:-1}" = 1 ] && export OWL_RATE_RAW=$RAW
# Peer station and Block Ack (nexmon images peerscb and later read the block at 0x22d600).
SCB=${SCB-0x22d600}; BA=${BA-0}
# The peer's scb has no rateset of its own: pin the 5 GHz rate the radiotap byte asks for (VHT40 MCS 7,
# one stream), so aggregates go out at it (nexmon thread, A-MPDU image).
echo "cur_etheraddr $(wl cur_etheraddr 2>&1 | tr -d ' ' | cut -c1-8)..." >>$A/retry.txt
# Keep the radio on 149: no power save, no scans (samara FINDINGS 5: scans took their radio off
# channel 55% of the time).
wl mpc 0 >/dev/null 2>&1; wl PM 0 >/dev/null 2>&1; wl scansuppress 1 >/dev/null 2>&1
echo "mpc $(wl mpc 2>&1) PM $(wl PM 2>&1) scansuppress $(wl scansuppress 2>&1) scb $SCB ba $BA" >>$A/retry.txt
# One read of the chip's ROM (0x0..0xaffff) for the A-MPDU work; it rides at the front of the blob.
if [ "${ROMREAD-0}" = 1 ]; then
    (dhd -i wlan0 membytes -r 0x0 0xb0000 >$A/rom.tmp 2>/dev/null
     if [ "$(wc -c <$A/rom.tmp)" != 720896 ]; then
         : >$A/rom.tmp; o=0
         while [ $o -lt 720896 ]; do dhd -i wlan0 membytes -r $(printf 0x%x $o) 0x800 >>$A/rom.tmp 2>/dev/null; o=$((o + 2048)); done
     fi
     [ "$(wc -c <$A/rom.tmp)" = 720896 ] && mv $A/rom.tmp $A/rom.bin) &
fi
# Fast path: VHT 40 MHz MCS 7 (raw 0x97, mapped by the fixed NEX.BIN), 250 us between unicast frames
# to keep the chip queue shallow without the old 2.5 ms serialisation.
pidof owl >/dev/null || OWL_SCB_BLOCK=$SCB OWL_BA=$BA OWL_RATE=${OWL_RATE:-24} OWL_GAP_US=${OWL_GAP:-250} OWL_BATCH=${OWL_BATCH:-32} $A/owl -i wlan0 -N -c 149 -S intersect >$A/owl.log 2>&1 </dev/null &
i=0
while [ ! -e /sys/class/net/awdl0 ] && [ $i -lt $NAPS ]; do nap; i=$((i + 1)); done
[ -e /sys/class/net/awdl0 ] || fail "no awdl0"
# OWL's start may set the channel through nl80211 (20 MHz): 80 MHz again for VHT frames.
[ "$CSW" != 149 ] && [ "$(wl chanspec 2>/dev/null)" != "$CS" ] && wl chanspec $CSW >/dev/null 2>&1
echo "chanspec after owl $(wl chanspec 2>/dev/null)" >>$A/retry.txt
# Camera 2026-12-11 (card-airdrop-e33): the upload held cwnd = ssthresh = 27 segments over a
# ~50 ms AWDL round trip, cut by 0.3% retransmits that may be reordering (chip retries) rather
# than loss. Wider reordering allowance, no restart from slow start after the accept wait, and a
# longer tun queue. TCPTUNE=0 leaves the kernel's defaults.
if [ "${TCPTUNE:-1}" = 1 ]; then
    echo 30 >/proc/sys/net/ipv4/tcp_reordering 2>/dev/null
    echo 0 >/proc/sys/net/ipv4/tcp_slow_start_after_idle 2>/dev/null
    echo 1 >/proc/sys/net/ipv4/tcp_no_metrics_save 2>/dev/null
    ifconfig awdl0 txqueuelen 2000 2>/dev/null
    # e34: cubic's HyStart left slow start at cwnd 75 on AWDL's jittery round trip
    # (TCPHystartDelayDetect 2); the window then grows only by cubic's curve.
    if [ "${HYSTART0:-0}" = 1 ]; then echo 0 >/sys/module/tcp_cubic/parameters/hystart 2>/dev/null; fi
    # e34: 19 loss recoveries in one photo, each cutting cwnd to 0.7x although the chip failed
    # only 7 frames. cubic's beta is read at each loss (bictcp_recalc_ssthresh), so 922/1024
    # cuts to 0.9x.
    # e35/e37: hystart 0 and beta 922 let the window grow, and the chip's pool drop grew with it
    # (e37: 6,065 pool drops, 6,386 fast retransmits, 30.4 s). Off until the gate holds the host.
    if [ -n "$CUBIC_BETA" ]; then echo "$CUBIC_BETA" >/sys/module/tcp_cubic/parameters/beta 2>/dev/null; fi
fi
say "starting service"
pidof adsend >/dev/null || $A/adsend -B -n X-T5 -c $A/cert.pem -k $A/key.pem >$A/svc.log 2>&1 </dev/null &
say "up"
# A watcher, every 3 s. It leaves a blob at the end of the shared pool, right after the menu's
# window (0x24630000, 0xd0000 bytes), which the camera side saves as CHIP.BIN when the menu is left:
# - normally the state of the link: the chip's counters, the interfaces, TCP, and the tails of
#   OWL's and the service's logs (camera 2026-12-11, card-airdrop-e16: the upload stopped at 9 MB
#   with nothing on the card to say why);
# - after a trap in the chip's firmware (the driver cannot bring it back): the driver's dump of
#   the chip's memory (819200 bytes, /tmp/mem_dump_*) and then the same text. The service is
#   stopped then, so the menu says to power off and on.
state() {
    echo "==== state $(cat /proc/uptime)"
    echo "==== ifconfig"; ifconfig wlan0 2>&1 | grep -E "packets|bytes"; ifconfig awdl0 2>&1 | grep -E "packets|bytes"
    echo "==== obss (chip CCA accounting, ms and %)"; wl dump obss 2>&1 | head -n 20; wl cca_stats 2>&1 | head -n 6
    echo "==== tcp buffers"; for f in tcp_rmem tcp_wmem tcp_window_scaling; do echo "$f $(cat /proc/sys/net/ipv4/$f)"; done; echo "core $(cat /proc/sys/net/core/rmem_max) $(cat /proc/sys/net/core/wmem_max)"
    echo "==== cpu (utime stime of dhd_dpc, owl, adsend; loadavg)"; for n in dhd_dpc owl adsend; do for q in $(pidof $n 2>/dev/null) $(ps 2>/dev/null | awk -v n="$n" 'index($NF, n) {print $1}'); do echo "$n $q $(awk '{print $14, $15}' /proc/$q/stat 2>/dev/null)"; done; done; cat /proc/loadavg
    echo "==== tcp"; cat /proc/net/tcp6 2>/dev/null | cut -c1-200; grep -E "^Tcp:" /proc/net/snmp 2>/dev/null | tail -n 1
    echo "==== fcrate3 gate counters (frames, pool drops, fc on, fc off, max queue, min pool free)"; dhd -i wlan0 membytes 0x22d190 32 2>&1 | head -n 4
    # The shared pool the gate watches (pointer at 0x1986cc): +8 free, +0xa total (pktpool_t, 추측).
    PP=$(dhd -i wlan0 membytes 0x1986cc 4 2>/dev/null | awk 'NR==1{print $5$4$3$2}'); echo "==== peer block (gen, mac, tid, flags, ssn, win, exp, vht, nss; sent on peer scb, failed lookups, scb)"; dhd -i wlan0 membytes 0x22d600 0x38 2>&1 | head -n 4; echo "==== ampdu"; wl dump ampdu 2>&1 | head -n 40; echo "==== rom $(wc -c <$A/rom.bin 2>/dev/null) bytes at the front of this blob"; echo "==== pool $PP"; [ -n "$PP" ] && dhd -i wlan0 membytes 0x$PP 16 2>&1 | head -n 2
    echo "==== dhd flow control"; dhd -i wlan0 dump 2>&1 | grep -i -E "flowcontrol|fc_|xoff|xon|tx_pktq|txq" | head -n 12
    echo "==== tcpext"; grep -E "^TcpExt:" /proc/net/netstat 2>/dev/null | cut -c1-2000
    echo "==== counters, one line per 3 s (newest last)"; tail -n 70 $A/hist.txt
    echo "==== $(cat $A/retry.txt)"
    echo "==== queues"; wl pktq_stats 2>&1 | head -n 24
    echo "==== owl inject errors"; grep -c "unable to inject" $A/owl.log
    echo "==== dmesg"; dmesg | grep -v -E "bus is down|WLC_SET_KEY|dlb_buf|cannot proceed|Repeats" | tail -c 7000
    c=$(wl cur_etheraddr 2>/dev/null | awk '{print tolower($NF)}'); w=$(cat /sys/class/net/awdl0/address 2>/dev/null)
    echo "==== chip address vs awdl0: $([ -n "$c" ] && [ "$c" = "$w" ] && echo same || echo differ)"
    t=$(le $(hx 0x22d638 4)); [ "$t" != 0x00000000 ] && echo "==== ampdu_tx +0x28 +0x30 +0x3c0: $(hx $(printf 0x%x $((t + 0x28))) 4) $(hx $(printf 0x%x $((t + 0x30))) 4) $(hx $(printf 0x%x $((t + 0x3c0))) 8)"
    echo "==== owl block ack"; grep -E "Block Ack|peer block|peer station" $A/owl.log | head -n 60
    echo "==== owl.log"; grep -v "unable to inject" $A/owl.log | tail -c 5000
    echo "==== svc.log"; tail -c 2500 $A/svc.log
}
# One line of the chip's counters per turn while it answers (the question is asked of the chip, so
# a chip that hangs without a trap shows up as the driver's "RX timed out" and a memory dump).
# hx ADDR N: N bytes from chip memory as one hex string; le WORDHEX: little-endian word as 0x...
hx() { dhd -i wlan0 membytes $1 $2 2>/dev/null | awk -v n=$(($2)) '{for(i=2;i<=17&&k<n;i++){printf "%s",$i;k++}}'; }
le() { echo "0x$(echo $1 | cut -c7-8)$(echo $1 | cut -c5-6)$(echo $1 | cut -c3-4)$(echo $1 | cut -c1-2)"; }
# A-MPDU state each sample (nexmon ampdu4): block, ini (state, pending, acked start, last released)
# and the ampdu_tx counter block.
agg() {
    b=$(hx 0x22d600 0x40); [ ${#b} = 128 ] || return
    ini=$(le $(echo $b | cut -c105-112)); cnt=$(le $(echo $b | cut -c121-128))
    o="blk=$(echo $b | cut -c65-104)"
    [ "$ini" != 0x00000000 ] && o="$o ini0=$(hx $ini 4) ini50=$(hx $(printf 0x%x $((ini + 0x50))) 16) inif8=$(hx $(printf 0x%x $((ini + 0xf8))) 2)"
    [ "$cnt" != 0x00000000 ] && o="$o cnt=$(hx $cnt 0xb0)"
    echo "$(cut -d' ' -f1 /proc/uptime) agg $o" >>$A/hist.txt
}
count() {
    c=$(wl counters 2>&1 | tr -s ' \n' ' ')
    o=""
    for k in txallfrm txfail txretrans txnobuf txphyerr txackfrm rxackucast rxnobuf rxbadfcs rxdfrmucastmbss rxf0ovfl rxdfrmocast rxmfrmocast rxcfrmocast rxrtsocast rxctsocast rxbeaconobss rxcrsglitch; do
        v=$(echo "$c" | sed -n "s/.* $k \([0-9]*\).*/\1/p"); o="$o $k=$v"
    done
    echo "$(cut -d' ' -f1 /proc/uptime)$o host=$(cat /sys/class/net/wlan0/statistics/tx_packets) inj=$(grep -c "unable to inject" $A/owl.log) pool=$(dhd -i wlan0 membytes 0x25d4d4 16 2>/dev/null | awk 'NR==1{print $10$9"/"$12$11}') fc=$(dhd -i wlan0 membytes 0x22d190 4 2>/dev/null | awk 'NR==1{print $2}') hold=$(dhd -i wlan0 membytes 0x22d374 4 2>/dev/null | awk 'NR==1{print $2}')" >>$A/hist.txt
}
(while sleep 3; do
    if ls /tmp/mem_dump_* >/dev/null 2>&1 || dmesg | grep -q -E "FIRMWARE HALTED|chip crash eventing"; then
        echo "FAIL Wi-Fi chip stopped: power off, on" >$A/status
        sleep 3
        state >$A/state.txt 2>&1
        killall adsend owl 2>/dev/null
        cat $A/state.txt $(ls /tmp/mem_dump_* 2>/dev/null | head -n 1) >$A/blob 2>/dev/null
        $A/mb 24630000 d0000 <$A/blob
        exit 0
    fi
    count
    [ "$BA" = 1 ] && agg
    state >$A/state.txt 2>&1
    if [ -s $A/rom.bin ]; then cat $A/state.txt $A/rom.bin | $A/mb 24630000 d0000; else $A/mb 24630000 d0000 <$A/state.txt; fi
done) >/dev/null 2>&1 </dev/null &
