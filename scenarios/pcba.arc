# Production test of a small power-supply board. Component values are drawn from
# their tolerances, some boards carry a defect, and the tester's gauge is noisy.
# All values are synthetic.

scenario "PCBA production test"
about "Screen boards for bad output voltage, leakage and slow start-up; track escapes and false rejects."
seed 7
run 2010 s
record every 5 s
solver auto

param boards = 200 in 1..2000
param takt = 10 s "time per board"
param defect_rate = 5 % in 0 %..50 %
param gauge_noise = 3 mV in 0 V..50 mV
param low_limit = 3.20 V
param high_limit = 3.40 V
param max_current = 60 mA
param max_start = 30 ms

part Board {
    # Feedback divider of a 1.25 V regulator, output filter and load.
    param top = 16.4 kohm * (1 + normal(0, 0.4 %))
    param bottom = 10 kohm * (1 + normal(0, 0.4 %))
    param reference = 1.25 V * (1 + normal(0, 0.5 %))
    param capacitor = 100 uF * (1 + normal(0, 8 %))
    param load = 75 ohm * (1 + normal(0, 1 %))
    # 0 good, 1 open divider, 2 solder bridge to ground, 3 wrong capacitor
    param defect = chance(defect_rate) ? 1 + floor(uniform(0, 3)) : 0

    let ratio = defect == 1 ? 3 : 1 + top / bottom
    let leak = defect == 2 ? 55 ohm : 100 kohm
    let farads = defect == 3 ? 10 * capacitor : capacitor

    var powered = 0
    let source = powered ? reference * ratio : 0 V
    let output = volts
    state volts = 0 V rate ((source - volts) / 50 ohm - volts / 10 kohm) / farads
    let current = volts / load + volts / leak

    var start_time = 0 s
    var good_voltage = 0
    var good_current = 0
    var good_start = 0
    var tested = 0
    var passed = 0

    at index * takt {
        powered = 1
        start_time = time
    }
    when volts > 3 V { good_start = time - start_time < max_start }
    at index * takt + 2 s {
        reading = volts + normal(0 V, gauge_noise)
        good_voltage = reading > low_limit and reading < high_limit
        sum += reading
        sum_square += reading * reading
    }
    at index * takt + 4 s { good_current = current + normal(0 A, 0.2 mA) < max_current }
    at index * takt + 6 s {
        tested = 1
        passed = good_voltage and good_current and good_start
        powered = 0
        done += 1
        if passed {
            accepted += 1
            if defect != 0 { escapes += 1; log "defect escaped, kind", defect }
        } else {
            rejected += 1
            if defect == 0 { false_rejects += 1; log "good board rejected, volts", reading / 1 V }
            else { log "defect caught, kind", defect }
        }
    }
}

use board[boards] = Board()

var reading = 0 V
var done = 0
var accepted = 0
var rejected = 0
var escapes = 0
var false_rejects = 0
var sum = 0 V
var sum_square = 0 V^2

let yield_rate [%] = done > 0 ? accepted / done : 1
let average = done > 0 ? sum / done : 3.3 V
let spread = done > 1 ? sqrt(max(sum_square / done - average ^ 2, 0 V^2)) : 0 V
let true_defects = sum(board.defect != 0)

measure first_pass_yield [%] = final(yield_rate)
measure escaped = final(escapes)
measure falsely_rejected = final(false_rejects)
measure voltage_sigma [mV] = final(spread)
measure defects_present = final(true_defects)

expect escaped == 0 "no defective board ships"
expect falsely_rejected <= 0.05 * boards "false rejects stay under 5 %"
