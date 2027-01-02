# Speed control of a DC motor: electrical and mechanical dynamics, a sampled PID
# controller with anti-windup, encoder noise, a set-point change and a load step.

scenario "Closed-loop motor control"
about "Tune a 1 kHz PID loop against overshoot, settling time and a load disturbance."
seed 3
run 3 s
record every 5 ms
solver auto tol 1e-8 step 1 ms

param kp = 0.12 V*s in 0 V*s..1 V*s
param ki = 1.6 V in 0 V..10 V
param kd = 0.0005 V*s2 in 0 V*s2..0.01 V*s2
param goal = 100 rad/s in 0 rad/s..250 rad/s
param load_step = 0.05 N*m in 0 N*m..0.2 N*m
param noise = 0.3 rad/s in 0 rad/s..5 rad/s

part Motor {
    in volts
    in load
    param resistance = 1.1 ohm
    param inductance = 0.9 mH
    param constant = 0.05 N*m/A
    param inertia = 0.00012 kg*m2
    param friction = 0.00002 N*m*s
    let back_emf = constant * speed
    state current = 0 A rate (volts - resistance * current - back_emf) / inductance
    state speed [rad/s] = 0 rad/s rate (constant * current - friction * speed - load) / inertia
    let power = volts * current
}

part Pid {
    in target
    in actual
    param period = 1 ms
    param limit = 24 V
    var integral = 0 V
    var last = 0 rad/s
    var output = 0 V
    every period {
        let_error = target - actual - normal(0 rad/s, noise)
        slope = 0.9 * slope + 0.1 * (let_error - last) / period
        last = let_error
        raw = kp * let_error + integral + kd * slope
        output = clamp(raw, -limit, limit)
        # Integrate only while the actuator can still follow.
        if raw == output or raw * let_error < 0 V/s { integral += ki * let_error * period }
    }
    var let_error = 0 rad/s
    var raw = 0 V
    var slope = 0 rad/s2
}

var target = 0 rad/s
var load = 0 N*m
at 0.1 s { target = goal }
at 1.5 s { load = load_step }

use pid = Pid(target = target, actual = motor.speed)
use motor = Motor(volts = pid.output, load = load)

let error [rad/s] = target - motor.speed
var settled = 0 s
every 1 ms {
    if time < 1.5 s and target > 0 rad/s and abs(error) > 0.02 * target { settled = time - 0.1 s }
}
state energy [J] = 0 J rate motor.power
state squared_error = 0 rad2/s rate error ^ 2

let over = target > 0 rad/s ? (motor.speed - target) / target : 0
measure overshoot [%] = max(over)
measure settling [ms] = final(settled)
measure final_error [rad/s] = final(error)
measure cost = final(squared_error)
measure peak_current = max(motor.current)

expect overshoot < 15 %
expect settling < 400 ms
expect abs(final_error) < 2 rad/s "the load step is rejected"
