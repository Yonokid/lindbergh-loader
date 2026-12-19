#!/bin/bash
# Run Answer x Answer's network side next to a satellite game on one machine. Needs root.
#
#   bridge axabr       192.168.41.10  the satellite game (its faked eth0 address)
#   netns axaterm      192.168.41.1   store terminal: server_init daemons (--arcade), sv.searchip, sv.strenum
#   netns axacenter    192.168.41.2   center, standing in for SEGA's MT/BT/DT servers: same daemons, no --arcade
#
# usage: term-up.sh <game>/elf/release     |     term-up.sh down
set -e
ST=${AXATERM_STATE:-/tmp/axaterm}
HERE=$(cd "$(dirname "$0")" && pwd)

for ns in axaterm axacenter; do
    ip netns pids $ns 2>/dev/null | xargs -r kill -9 2>/dev/null || true
    ip netns del $ns 2>/dev/null || true
done
ip link del axabr 2>/dev/null || true
[ "$1" = down ] && exit 0
REL=$(cd "${1:?path to elf/release}" && pwd)

ip link add axabr type bridge
ip addr add 192.168.41.10/24 dev axabr
ip link set axabr up
# the satellite's UDP search goes to 255.255.255.255:30500
ip route replace 255.255.255.255/32 dev axabr src 192.168.41.10
for n in 1 2; do
    ns=$([ $n = 1 ] && echo axaterm || echo axacenter)
    ip netns add $ns
    ip link add axa$n type veth peer name eth0 netns $ns
    ip link set axa$n master axabr up
    ip -n $ns addr add 192.168.41.$n/24 dev eth0
    ip -n $ns link set eth0 up
    ip -n $ns link set lo up
    ip -n $ns route add default via 192.168.41.10
done

# Copies named t<name>: the satellite's client_exit loops on `pgrep -x q2serv_master` etc. and must not see these.
mkdir -p $ST/bin $ST/spool /var/spool/q2serv_master
for b in q2battled q2matchd q2transd q2serv_battle q2serv_match q2serv_master; do cp -f "$REL/$b" $ST/bin/t$b; done
python3 "$HERE/q2patch.py" $ST/bin/t*
# center file (normally fetched by the terminal game from setinfo.cgi): arcade id, MT/BT/DT host, MT/BT/DT port (DT = transd)
echo "${AXA_CENTER:-1 192.168.41.2 192.168.41.2 192.168.41.2 30100 30200 32400}" > $ST/spool/center

# run <netns> <state dir> <extra shell> <daemon command lines...>
run() {
    local ns=$1 dir=$2 extra=$3 cmds=""; shift 3
    for c in "$@"; do mkdir -p $dir/${c%% *}; cmds="$cmds $ST/bin/t$c --logdir=$dir/${c%% *};"; done
    setsid ip netns exec $ns unshare -m sh -c "
        mount --bind $ST/spool /var/spool/q2serv_master
        cd '$REL'
        $extra
        $cmds
        exec sleep infinity" > $dir/init.log 2>&1 < /dev/null &
}
run axaterm $ST/term "
    setsid python3 -u '$HERE/searchip.py' 192.168.41.1 > $ST/searchip.log 2>&1 < /dev/null &
    setsid python3 -u '$HERE/strenum.py' $ST/strenum.txt > $ST/strenum.log 2>&1 < /dev/null &" \
    'q2battled --thread_num=2 --arcade' 'q2matchd --thread_num=2 --arcade' 'q2transd --thread_num=32' \
    'q2serv_battle --thread_num=2 --arcade --backend=127.0.0.1' 'q2serv_match --thread_num=2 --arcade --backend=127.0.0.1' \
    'q2serv_master --thread_num=32'
run axacenter $ST/center "" \
    'q2battled --thread_num=2' 'q2matchd --thread_num=2' 'q2transd --thread_num=32' \
    'q2serv_battle --thread_num=2 --backend=127.0.0.1' 'q2serv_match --thread_num=2 --backend=127.0.0.1'
sleep 3
for ns in axaterm axacenter; do echo "== $ns"; ip netns pids $ns | xargs -r ps -o pid=,args= -p; done
