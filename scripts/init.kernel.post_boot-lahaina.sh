#!/system/bin/sh

#=============================================================================
# Copyright (c) 2020-2021 Qualcomm Technologies, Inc.
# All Rights Reserved.
# Confidential and Proprietary - Qualcomm Technologies, Inc.
#
# Copyright (c) 2009-2012, 2014-2019, The Linux Foundation. All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are met:
#     * Redistributions of source code must retain the above copyright
#       notice, this list of conditions and the following disclaimer.
#     * Redistributions in binary form must reproduce the above copyright
#       notice, this list of conditions and the following disclaimer in the
#       documentation and/or other materials provided with the distribution.
#     * Neither the name of The Linux Foundation nor
#       the names of its contributors may be used to endorse or promote
#       products derived from this software without specific prior written
#       permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
# AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
# IMPLIED WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
# NON-INFRINGEMENT ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
# CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
# EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
# PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
# OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
# WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
# OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
# ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#=============================================================================

# The post boot script of the kernel. init runs it from post-fs-data on (see
# init/post_boot.c), in three steps:
#  1. every post boot script of the ROM is covered with one that does nothing,
#  2. after the boot the settings below are written,
#  3. the covers are taken away again, so nothing of this stays mounted.
# The paths are read from the init files of the ROM. If a ROM starts its script
# in a way that is not found here, the settings are still written, after it.

exec > /dev/null 2>&1

T=/dev/.post_boot
PROP=vendor.post_boot.parsed
CPU=/sys/devices/system/cpu
INIT_DIRS="/vendor/etc/init /odm/etc/init /system/etc/init /system_ext/etc/init /product/etc/init"
ok=0; refused=""; missing=0; covered=""

log() { echo "post_boot: $*" > /dev/kmsg; }

# w <file> <value>: write a value, count what the kernel does not have
w() {
	if [ ! -e "$1" ]; then
		missing=$((missing + 1))
	elif echo "$2" > "$1"; then
		ok=$((ok + 1))
	else
		refused="$refused ${1#/sys/devices/}"
	fi
}

# lowest <devfreq folder>: let it go down to its lowest frequency
lowest() { w "$1/min_freq" "$(cut -d ' ' -f 1 "$1/available_frequencies")"; }

# cover <file> <new content>: mount the new content over a file of the ROM
cover() {
	local new="$T/$(echo "$1" | tr / _)"

	cat > "$new"
	chown root:shell "$new"
	chmod 755 "$new"
	chcon "$(stat -c %C "$1")" "$new"
	mount -o bind "$new" "$1" && covered="$covered $1"
}

stock_scripts() {
	{
		grep -rhoE '/(vendor|odm|system|system_ext|product)/[^ ]*post_boot[^ ]*' $INIT_DIRS
		ls /vendor/bin/*post_boot* /odm/bin/*post_boot* \
		   /system/bin/*post_boot* /system_ext/bin/*post_boot*
	} | sort -u | while read -r f; do [ -f "$f" ] && echo "$f"; done
}

[ -e /sbin/recovery ] && exit
[ -e /system/bin/recovery ] && [ ! -d /vendor/etc/init ] && exit

mkdir -m 700 $T && mount -t tmpfs -o mode=755 tmpfs $T || exit

#
# 1. Before the services of the ROM start
#
for f in $(stock_scripts); do
	# "0" tells step 2 that the ROM ran this and not its own script
	cover "$f" <<-EOF
	#!/vendor/bin/sh
	setprop $PROP 0
	EOF
done
if [ -n "$covered" ]; then
	log "covered$covered"
else
	log "found no post boot script in this ROM"
fi

# The table of the perf HAL has nearly all boosts of lahaina switched off. The
# HAL then answers every request with an error (Failed to acquire lock).
f=/vendor/etc/perf/perfboostsconfig.xml
if grep -qE 'Enable="false".*Target="lahaina"' $f; then
	sed '/Target="lahaina"/s/Enable="false"/Enable="true"/' $f > $T/boosts
	cover $f < $T/boosts
fi

# Swap in compressed memory, half of the RAM, in steps of 4 MiB
if [ -b /dev/block/zram0 ] && ! grep -q zram /proc/swaps; then
	kb=$(awk '/^MemTotal/ { print $2 }' /proc/meminfo)
	w /sys/block/zram0/comp_algorithm lz4
	w /sys/block/zram0/disksize $((kb / 8192 * 4))M
	mkswap /dev/block/zram0
	swapon -p 32758 /dev/block/zram0
fi

#
# 2. After the boot
#
while [ "$(getprop sys.boot_completed)" != 1 ]; do sleep 1; done

# The ROM starts its script now. Give it the time to run.
n=0
while [ -z "$(getprop $PROP)" ] && [ $n -lt 20 ]; do sleep 1; n=$((n + 1)); done
case "$(getprop $PROP)" in
0)	log "the script of the ROM is replaced" ;;
"")	log "the ROM started no post boot script" ;;
*)	log "the script of the ROM did run, its settings are overwritten now" ;;
esac

# Memory
w /proc/sys/vm/page-cluster 0
w /proc/sys/vm/watermark_boost_factor 0
for q in /sys/block/dm-*/queue/read_ahead_kb; do
	d=${q#/sys/block/}
	if grep -q "^/dev/block/${d%%/*} [^ ]* erofs" /proc/mounts; then
		w $q 128
	else
		w $q 512
	fi
done

# CPU sets
w /dev/cpuset/background/cpus 0-3
w /dev/cpuset/system-background/cpus 0-3

# Load tracking and placement of the scheduler
K=/proc/sys/kernel
w $K/sched_upmigrate "95 95"
w $K/sched_downmigrate "85 85"
w $K/sched_group_upmigrate 100
w $K/sched_group_downmigrate 85
w $K/sched_walt_rotate_big_tasks 1
w $K/sched_coloc_downmigrate_ns 400000000
w $K/sched_coloc_busy_hyst_cpu_ns "39000000 39000000 39000000 39000000 39000000 39000000 39000000 5000000"
w $K/sched_coloc_busy_hysteresis_enable_cpus 240
w $K/sched_coloc_busy_hyst_cpu_busy_pct "10 10 10 10 10 10 10 95"
w $K/walt_low_latency_task_threshold 325
w $K/sched_min_task_util_for_colocation 162
# Sum up the load of the app on the screen and speed up tasks that run for long.
# It only counts while there is work. The writes are counted, so start at 0.
w $K/sched_boost 0
w $K/sched_boost 1

# CPU frequencies
for p in $CPU/cpufreq/policy*; do w $p/scaling_governor schedutil; done
w $CPU/cpufreq/policy0/scaling_min_freq 806400
w $CPU/cpu_boost/input_boost_freq 0:1401600
w $CPU/cpu_boost/input_boost_ms 200

# Buses between the CPUs, the caches and the memory
SOC=/sys/devices/platform/soc
hwmon() {	# <folder> <io %> <down thres> <up scale> <max freq>
	lowest $1
	w $1/bw_hwmon/sample_ms 4
	w $1/bw_hwmon/io_percent $2
	w $1/bw_hwmon/hist_memory 20
	w $1/bw_hwmon/hyst_length 10
	w $1/bw_hwmon/down_thres $3
	w $1/bw_hwmon/guard_band_mbps 0
	w $1/bw_hwmon/up_scale $4
	w $1/bw_hwmon/idle_mbps 1600
	w $1/max_freq $5
	w $1/polling_interval 40
}
for d in $SOC/*cpu-cpu-llcc-bw/devfreq/*cpu-cpu-llcc-bw; do
	w $d/bw_hwmon/mbps_zones "4577 7110 9155 12298 14236 15258"
	hwmon $d 80 30 250 12298
done
for d in $SOC/*cpu-llcc-ddr-bw/devfreq/*cpu-llcc-ddr-bw; do
	case "$(od -An -tx /proc/device-tree/memory/ddr_device_type)" in
	*07*)	w $d/bw_hwmon/mbps_zones "1720 2086 2929 3879 5931 6515 8136" ;;
	*08*)	w $d/bw_hwmon/mbps_zones "1720 2086 2929 3879 6515 7980 12191" ;;
	esac
	hwmon $d 80 30 250 6515
done
for d in $SOC/*snoop-l3-bw/devfreq/*snoop-l3-bw; do
	hwmon $d 10 0 0 9155
done
for d in $SOC/*lat/devfreq/*lat $SOC/*latfloor/devfreq/*latfloor; do
	lowest $d
	w $d/polling_interval 8
	case "$d" in
	*cpu7-cpu*latfloor)		w $d/mem_latency/ratio_ceil 25000 ;;
	*latfloor)			;;
	*qoslat)			w $d/mem_latency/ratio_ceil 50 ;;
	*cpu7-cpu-l3-lat)		w $d/mem_latency/ratio_ceil 20000 ;;
	*cpu[456]-cpu-l3-lat)		w $d/mem_latency/ratio_ceil 4000 ;;
	*)				w $d/mem_latency/ratio_ceil 400 ;;
	esac
done

# Storage: let the clock of the UFS controller follow the load
w /sys/class/scsi_host/host0/../../../clkscale_enable 1

# Sleep
w /sys/module/lpm_levels/parameters/sleep_disabled N
w /sys/power/mem_sleep deep

# The perf HAL waits for this
setprop $PROP 1

# The ROM now binds the interrupts of the display and the GPU to one CPU, by
# the numbers they had in the kernel of the ROM. Here these are other devices.
sleep 1
for i in $(grep -rhoE '/proc/irq/[0-9]+/smp_affinity_list' $INIT_DIRS | sort -u); do
	w ${i%_list} "$(cat /proc/irq/default_smp_affinity)"
done

#
# 3. Take the covers away
#
for f in $covered; do umount -l "$f"; done
umount -l $T
rmdir $T

log "$ok values written, $missing not in this kernel${refused:+, refused:$refused}"
