# A rack of servers cooled by shared fans. Air warms as it passes each server,
# load moves between machines, and one temperature sensor fails.

scenario "Server rack thermal management"
about "Compare fan policies on chip temperature and fan energy while one sensor dies."
seed 5
run 4 h
record every 20 s
solver auto tol 1e-6 step 20 s

param servers = 12 in 2..1000
param inlet = 24 degC in 10 degC..35 degC
param policy = 1 in 0..2 "0 fixed speed, 1 hottest sensor, 2 sensor plus load"
param distrust = 1 in 0..1 "1 treats an impossible reading as hot"
param limit = 80 degC
param goal = 70 degC in 50 degC..80 degC
param fixed_speed = 70 % in 20 %..100 %

part Server {
    in air
    in airflow
    param idle = 90 W
    param active = 260 W
    param chip_heat = 400 J/K
    param sink_heat = 1800 J/K
    var load = uniform(0.2, 0.6)
    every 60 s phase index * 1 s {
        load = clamp(load + normal(0, 0.12) + 0.1 * (0.45 - load), 0, 1)
    }
    let power = idle + active * load
    # Forced convection improves with airflow to the 0.8 power.
    let sink = 9 W/K * (airflow / 0.05 m3/s) ^ 0.8
    state chip = 50 degC rate (power - 12 W/K * (chip - fin)) / chip_heat
    state fin = 40 degC rate (12 W/K * (chip - fin) - sink * (fin - air)) / sink_heat
    # Duct air follows the heat it picks up within a couple of seconds.
    state outlet = 30 degC rate (air + sink * (fin - air) / (1206 J/(m3*K) * airflow) - outlet) / 2 s

    fault dead
    var reading = 50 degC
    let usable [degC] = distrust == 1 and reading < 10 degC ? goal + 8 K : reading
    every 2 s {
        # A dead sensor reads 0 degC, which a trusting controller takes for cool.
        reading = dead ? 0 degC : chip + normal(0 K, 0.5 K)
    }
}

part Cooling {
    in hottest
    in load
    var speed = 50 %
    var trim = 50 %
    every 2 s phase 1 s {
        trim = clamp(trim + 0.004 * (hottest - goal) / 1 K, 20 %, 100 %)
        wanted = policy == 0 ? fixed_speed : clamp(trim + 0.05 * (hottest - goal) / 1 K + (policy == 2 ? 0.5 * (load - 0.45) : 0), 20 %, 100 %)
        speed += clamp(wanted - speed, -5 %, 5 %)
    }
    var wanted = 50 %
    let airflow = 0.12 m3/s * speed
    let power = 45 W * servers * speed ^ 3
}

# Every second server draws air already warmed by its neighbour.
use server[servers] = Server(
    air = mod(index, 2) == 0 ? inlet : server[index - 1].outlet,
    airflow = cooling.airflow)
use cooling = Cooling(hottest = max(server.usable), load = mean(server.load))

at 2 h { server[3].dead = 1; log "temperature sensor 3 dies" }

let hottest [degC] = max(server.chip)
let coolest [degC] = min(server.chip)
let heat = sum(server.power)
state fan_energy [kWh] = 0 J rate cooling.power
state heat_energy [kWh] = 0 J rate heat
state over_limit = 0 s rate hottest > limit ? 1 : 0

measure peak = max(hottest)
measure average = mean(hottest)
measure fan_used [kWh] = final(fan_energy)
measure overhead [%] = final(heat_energy > 0 J ? fan_energy / heat_energy : 0)
measure time_over [s] = final(over_limit)

expect time_over < 60 s "chips stay under their limit"
