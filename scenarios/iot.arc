# Battery sensors on a shared, lossy radio channel reporting to one gateway.
# Nodes keep unacknowledged samples and recover after an outage.

scenario "Distributed IoT network"
about "Sixty battery nodes share one channel; distance, contention and a partition shape delivery."
seed 11
run 6 h
record every 1 min
solver auto

param nodes = 60 in 1..100000
param interval = 60 s in 1 s..1 h "reporting interval"
param radius = 900 m in 50 m..3000 m
param channel_rate = 9.6 kbps in 1 kbps..250 kbps
param transmit_dbm = 14 in -10..27

fault partition at 2 h for 30 min "gateway unreachable"

# One half-duplex channel for everybody: airtime is the scarce resource.
link up {
    rate channel_rate
    latency 5 ms
    jitter 20 ms
    queue 40
    loss partition ? 100 % : 0 %
}
link down {
    rate channel_rate
    latency 5 ms
    loss partition ? 100 % : 0 %
}

part Node {
    param distance = radius * sqrt(uniform(0, 1))
    param shadowing = normal(0, 4)
    # Log-distance path loss at 868 MHz, exponent 3.1, against a noise floor.
    let path_loss = 31.2 + 31 * log10(max(distance, 1 m) / 1 m) + shadowing
    let snr = transmit_dbm - path_loss + 117
    let success = 1 / (1 + exp(-(snr - 6) / 1.5))

    var taken = 0
    var acked = 0
    var heard = 0
    var born = 0 s
    var delay = 0 s
    let backlog = taken - acked

    state battery [mAh] = 2400 mAh rate -8 uA

    every interval phase interval * index / nodes {
        taken += 1
        battery -= 45 mA * 38 B / channel_rate
        if chance(success) {
            send up (18 B + min(backlog, 20) * 1 B) { heard = taken, born = time }
        } else { faded += 1 }
    }
    on heard {
        delay = time - born
        last_delay = delay
        received += 1
        send down 12 B { acked = heard }
    }
}

use node[nodes] = Node()

var faded = 0
var received = 0
var last_delay = 0 s

let taken = sum(node.taken)
let delivered [%] = taken > 0 ? sum(node.acked) / taken : 1
let backlog = sum(node.backlog)
let worst_backlog = max(node.backlog)
let utilization [%] = time > 0 s ? up.airtime / time : 0
let battery_low [mAh] = min(node.battery)
let lost = up.lost
let dropped = up.dropped

measure delivery [%] = final(delivered)
measure peak_backlog = max(worst_backlog)
measure channel_use [%] = final(utilization)
measure slowest [ms] = max(last_delay)
measure battery_left [mAh] = final(battery_low)

expect delivery > 85 % "most samples reach the gateway once the partition heals"
