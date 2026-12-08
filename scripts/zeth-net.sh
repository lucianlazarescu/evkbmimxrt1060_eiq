#!/usr/bin/env bash
set -euo pipefail

IFACE="${ZETH_IFACE:-zeth}"
TAP_USER="${ZETH_USER:-${SUDO_USER:-$USER}}"
HOST_IP="${ZETH_HOST_IP:-192.0.2.2/24}"
SUBNET="${ZETH_SUBNET:-192.0.2.0/24}"
DHCP_START="${ZETH_DHCP_START:-192.0.2.10}"
DHCP_END="${ZETH_DHCP_END:-192.0.2.50}"
ROUTER_IP="${ZETH_ROUTER_IP:-192.0.2.2}"
DNS_IP="${ZETH_DNS_IP:-192.0.2.2}"
PID_FILE="${ZETH_PID_FILE:-/run/dnsmasq-${IFACE}.pid}"
LEASE_FILE="${ZETH_LEASE_FILE:-/var/lib/misc/dnsmasq-${IFACE}.leases}"

ENABLE_NAT=0
ENABLE_FOREGROUND=0
DELETE_ON_STOP=1
ACTION=""

usage() {
	cat <<'EOF'
Usage: zeth-net.sh <start|stop|restart|status> [options]

Commands:
  start       Create/configure TAP interface, start DHCP dnsmasq, optionally enable NAT
  stop        Stop DHCP dnsmasq and remove (or bring down) the TAP interface
  restart     Stop then start
  status      Show TAP interface, NAT rule, and dnsmasq process status

Options:
  --nat         Enable IPv4 forwarding and MASQUERADE NAT for SUBNET (default: off)
  --foreground  Run dnsmasq in foreground instead of background daemon
  --keep-link   On stop, bring interface DOWN instead of deleting it
  -h, --help    Show this help message
EOF
}

require_root() {
	if [ "${EUID:-$(id -u)}" -ne 0 ]; then
		echo "Error: run with sudo or as root." >&2
		exit 1
	fi
}

nat_enable() {
	sysctl -w net.ipv4.ip_forward=1 >/dev/null
	if ! iptables -t nat -C POSTROUTING -s "$SUBNET" -j MASQUERADE 2>/dev/null; then
		iptables -t nat -A POSTROUTING -s "$SUBNET" -j MASQUERADE
	fi
}

nat_disable() {
	while iptables -t nat -C POSTROUTING -s "$SUBNET" -j MASQUERADE 2>/dev/null; do
		iptables -t nat -D POSTROUTING -s "$SUBNET" -j MASQUERADE
	done
}

do_start() {
	require_root

	if ! ip link show "$IFACE" >/dev/null 2>&1; then
		ip tuntap add name "$IFACE" mode tap user "$TAP_USER"
	fi

	if ! ip addr show dev "$IFACE" | grep -q "inet ${HOST_IP%/*}/"; then
		ip addr add "$HOST_IP" dev "$IFACE"
	fi

	ip link set "$IFACE" up

	if [ "$ENABLE_NAT" -eq 1 ]; then
		nat_enable
	fi

	mkdir -p /var/lib/misc "$(dirname "$PID_FILE")"

	if [ -f "$PID_FILE" ] && kill -0 "$(cat "$PID_FILE")" 2>/dev/null; then
		echo "dnsmasq already running for $IFACE (PID $(cat "$PID_FILE"))."
		return 0
	fi

	args=(
		--port=0
		--interface="$IFACE"
		--bind-interfaces
		--pid-file="$PID_FILE"
		--dhcp-leasefile="$LEASE_FILE"
		--dhcp-range="${DHCP_START},${DHCP_END},255.255.255.0,12h"
		--dhcp-option="option:router,${ROUTER_IP}"
		--dhcp-option="option:dns-server,${DNS_IP}"
	)

	if [ "$ENABLE_FOREGROUND" -eq 1 ]; then
		exec dnsmasq --keep-in-foreground "${args[@]}"
	else
		dnsmasq "${args[@]}"
		echo "Started $IFACE ($HOST_IP) and DHCP (${DHCP_START}..${DHCP_END})."
	fi
}

do_stop() {
	require_root

	if [ -f "$PID_FILE" ]; then
		pid="$(cat "$PID_FILE")"
		if kill -0 "$pid" 2>/dev/null; then
			kill "$pid"
		fi
		rm -f "$PID_FILE"
	fi

	pkill -f "dnsmasq.*--interface=${IFACE}(\s|$)" 2>/dev/null || true

	if [ "$ENABLE_NAT" -eq 1 ]; then
		nat_disable
	fi

	if ip link show "$IFACE" >/dev/null 2>&1; then
		if [ "$DELETE_ON_STOP" -eq 1 ]; then
			ip link delete "$IFACE"
			echo "Stopped dnsmasq and deleted $IFACE."
		else
			ip link set "$IFACE" down
			echo "Stopped dnsmasq and brought $IFACE down."
		fi
	else
		echo "Stopped dnsmasq ($IFACE already absent)."
	fi
}

do_status() {
	echo "=== Interface ($IFACE) ==="
	if ip addr show "$IFACE" 2>/dev/null; then
		:
	else
		echo "Interface $IFACE does not exist."
	fi

	echo "=== dnsmasq ==="
	if [ -f "$PID_FILE" ] && kill -0 "$(cat "$PID_FILE")" 2>/dev/null; then
		echo "Running (PID $(cat "$PID_FILE"))"
	else
		pgrep -a "dnsmasq.*${IFACE}" || echo "Not running."
	fi

	echo "=== NAT ($SUBNET) ==="
	iptables -t nat -S POSTROUTING 2>/dev/null | grep -F -- "$SUBNET" || echo "No MASQUERADE rule for $SUBNET."
}

while [ "$#" -gt 0 ]; do
	case "$1" in
	start|stop|restart|status)
		ACTION="$1"
		shift
		;;
	--nat)
		ENABLE_NAT=1
		shift
		;;
	--foreground)
		ENABLE_FOREGROUND=1
		shift
		;;
	--keep-link)
		DELETE_ON_STOP=0
		shift
		;;
	-h|--help)
		usage
		exit 0
		;;
	*)
		echo "Unknown argument: $1" >&2
		usage >&2
		exit 1
		;;
	esac
done

if [ -z "$ACTION" ]; then
	usage >&2
	exit 1
fi

case "$ACTION" in
start)
	do_start
	;;
stop)
	do_stop
	;;
restart)
	do_stop
	do_start
	;;
status)
	do_status
	;;
esac