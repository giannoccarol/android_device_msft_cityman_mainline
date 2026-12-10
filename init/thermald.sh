#!/vendor/bin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# CPU thermal limits of the stock msm_thermal driver and thermal-engine, which
# the mainline kernel lacks: frequency steps from 60 C, cores taken offline
# from 80 C (cpu7 also while the skin is hot), and a shutdown at 100 C.

C=/sys/devices/system/cpu
cpu_temps=
for z in /sys/class/thermal/thermal_zone*; do
    case "$(cat $z/type)" in
    cpu*-thermal) cpu_temps="$cpu_temps $z/temp" ;;
    quiet-therm) skin=$z/temp ;;
    esac
done

# Without the zones there is nothing to go by: fail, and let init retry
if [ -z "$cpu_temps" ] || [ -z "$skin" ]; then
    echo "oneplus2_thermald: no CPU or skin thermal zones" > /dev/kmsg
    sleep 5
    exit 1
fi

# The A57 policy is unreadable while all its cores are offline
echo 1 > $C/cpu4/online
set -A f0 $(cat $C/cpufreq/policy0/scaling_available_frequencies)
set -A f4 $(cat $C/cpufreq/policy4/scaling_available_frequencies)
n0=${#f0[*]}; n4=${#f4[*]}
i0=$((n0 - 1)); i4=$((n4 - 1))
off=0           # cores offline, taken in the order of $order
order="7 6 5 4 3 2 1"
skin_hot=0
tick=0

set_freqs() {
    echo ${f0[$i0]} > $C/cpufreq/policy0/scaling_max_freq
    echo ${f4[$i4]} > $C/cpufreq/policy4/scaling_max_freq 2>/dev/null
}

set_online() {
    n=0
    up=0
    for c in $order; do
        n=$((n + 1))
        if [ $n -le $1 ]; then v=0; else v=1; fi
        if [ "$(cat $C/cpu$c/online)" != $v ]; then
            echo $v > $C/cpu$c/online
            [ $v = 1 ] && up=1
        fi
    done
    # a policy whose cores were all offline comes back unlimited
    [ $up = 1 ] && set_freqs
}

while :; do
    t=0
    for f in $cpu_temps; do
        v=$(cat $f)
        [ "$v" -gt $t ] && t=$v
    done
    s=$(cat $skin 2>/dev/null || echo 0)

    # Frequency: 2 steps down per 250 ms poll from 60 C, 1 step up per
    # second below 50 C (stock limit-temp 60, hysteresis 10, freq-step 2)
    if [ $t -ge 60000 ]; then
        i0=$((i0 - 2)); i4=$((i4 - 2))
        [ $i0 -lt 0 ] && i0=0
        [ $i4 -lt 0 ] && i4=0
        set_freqs
    elif [ $t -lt 50000 ] && [ $((tick % 4)) = 0 ] &&
         { [ $i0 -lt $((n0 - 1)) ] || [ $i4 -lt $((n4 - 1)) ]; }; then
        [ $i0 -lt $((n0 - 1)) ] && i0=$((i0 + 1))
        [ $i4 -lt $((n4 - 1)) ] && i4=$((i4 + 1))
        set_freqs
    fi

    # Shutdown before the hardware's own critical trip
    if [ $t -ge 100000 ]; then
        echo "oneplus2_thermald: CPU at $t, shutting down" > /dev/kmsg
        setprop sys.powerctl shutdown,thermal
        sleep 5
    fi

    # Skin: stock offlines cpu7 from 45 C (quiet_therm, clears at 42)
    if [ $s -ge 45000 ]; then skin_hot=1
    elif [ $s -lt 42000 ]; then skin_hot=0
    fi

    # Cores: one more offline per second from 80 C, one back per second
    # below 70 C (stock core-limit-temp 80, hysteresis 10, mask 0xfe)
    if [ $((tick % 4)) = 0 ]; then
        if [ $t -ge 80000 ] && [ $off -lt 7 ]; then
            off=$((off + 1))
        elif [ $t -lt 70000 ] && [ $off -gt 0 ]; then
            off=$((off - 1))
        fi
    fi
    want=$off
    [ $skin_hot = 1 ] && [ $want -lt 1 ] && want=1
    set_online $want

    tick=$((tick + 1))
    sleep 0.25
done
