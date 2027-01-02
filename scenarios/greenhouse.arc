# Intelligent greenhouse: climate physics, noisy sensing, radio telemetry,
# feedback control, device faults and energy use over three days.

scenario "Intelligent greenhouse"
about "Keep a 200 m2 greenhouse in range through heat, cloud, lost packets and a jammed fan."
seed 42
run 72 h
record every 5 min
solver auto tol 1e-6 step 5 min

param target = 25 degC in 15 degC..32 degC "cooling starts above this"
param floor_temp = 17 degC in 5 degC..24 degC "heating starts below this"
param band = 1.5 K in 0.2 K..5 K "gap between switching on and off"

# Air carries at most this much water vapour (Tetens equation, ideal gas).
part Saturation {
    in temp
    let celsius = (temp - 0 degC) / 1 K
    let pressure = 610.8 Pa * exp(17.27 * celsius / (celsius + 237.3))
    let density = pressure / (461.5 J/(kg*K) * temp)
}

part Weather {
    param average = 24 degC in 0 degC..40 degC
    param swing = 7 K in 0 K..15 K
    param peak_sun = 850 W/m2 in 0 W/m2..1100 W/m2
    param humidity = 60 % in 10 %..100 %
    var cloud = 0.2
    every 15 min {
        cloud = clamp(cloud + normal(0, 0.12) + 0.1 * (0.3 - cloud), 0, 1)
    }
    let temp [degC] = average + swing * sin(2 * pi * (time - 9 h) / 24 h)
    let sun = peak_sun * max(0, sin(2 * pi * (time - 6 h) / 24 h)) * (1 - 0.75 * cloud)
    use air = Saturation(temp = temp)
    let vapor = humidity * air.density
}

part House {
    in outside
    in outside_vapor
    in sun
    in airflow
    in heat
    in mist
    param area = 200 m2
    param volume = 800 m3
    param cover = 380 m2
    param loss = 5.5 W/m2/K in 1 W/m2/K..12 W/m2/K
    param heat_capacity = 9 MJ/K
    param leak = 0.15 m3/s
    let flow = leak + airflow
    let solar = 0.65 * sun * area
    let transpiration = 0.45 * solar / 2.45 MJ/kg * (1.05 - min(humidity, 1.05))
    use air = Saturation(temp = temp)
    let humidity [%] = vapor / air.density
    # Vapour above saturation settles on the cover and gives its heat back.
    let condensation = max(vapor - air.density, 0) * volume / 5 min
    state temp = 22 degC rate (loss * cover * (outside - temp) + solar + heat
        - 1206 J/(m3*K) * flow * (temp - outside)
        - 2.45 MJ/kg * (transpiration + mist - condensation)) / heat_capacity
    state vapor = 0.013 kg/m3 rate (transpiration + mist - condensation + flow * (outside_vapor - vapor)) / volume
}

part Sensor {
    in value
    param period = 30 s in 1 s..10 min
    param noise = 0.25 K
    param drift = 0.02 K
    fault stuck
    var bias = 0 K
    var reading = 22 degC
    every period {
        bias += normal(0 K, drift) - 0.01 * bias
        if not stuck { reading = value + bias + normal(0 K, noise) }
    }
}

part Fan {
    in command
    param rated_flow = 9 m3/s
    param rated_power = 1.1 kW
    fault jammed
    let running = command and not jammed
    let flow = running ? rated_flow : 0 m3/s
    let power = command ? (jammed ? 2.5 * rated_power : rated_power) : 0 W
}

part Heater {
    in command
    param rated = 60 kW
    let heat = command * rated
}

part Mister {
    in command
    param rate_max = 0.02 kg/s
    let water = command * rate_max
    let power = command * 400 W
}

# The controller only knows what the radio delivered.
part Controller {
    in reading
    var seen = 22 degC
    var age_from = 0 s
    var fan = 0
    var heater = 0
    var mister = 0
    fault radio_down at 30 h for 3 h "gateway outage"
    link radio {
        rate 20 kbps
        latency 80 ms
        jitter 400 ms
        loss radio_down ? 100 % : 4 %
        retry 2
    }
    every 30 s phase 5 s {
        send radio 24 B { seen = reading, age_from = time }
    }
    on seen {
        if seen > target { fan = 1 }
        if seen < target - band { fan = 0 }
        mister = seen > target + 3 K
        if seen < floor_temp { heater = 1 }
        if seen > floor_temp + band { heater = 0 }
    }
    let staleness = time - age_from
}

use weather = Weather()
use house = House(outside = weather.temp, outside_vapor = weather.vapor, sun = weather.sun,
    airflow = fan.flow, heat = heater.heat, mist = mister.water)
use sensor = Sensor(value = house.temp)
use control = Controller(reading = sensor.reading)
use fan = Fan(command = control.fan)
use heater = Heater(command = control.heater)
use mister = Mister(command = control.mister)

at 61 h { fan.jammed = 1; log "fan bearing seizes" }
at 64 h { fan.jammed = 0; log "fan replaced" }

let power = fan.power + heater.heat + mister.power
state energy [kWh] = 0 J rate power
state too_hot [h] = 0 s rate house.temp > 32 degC ? 1 : 0

when house.temp > 35 degC { log "crop heat alarm" }

measure peak_temp = max(house.temp)
measure low_temp = min(house.temp)
measure mean_temp = mean(house.temp)
measure energy_used = final(energy)
measure hot_time [h] = final(too_hot)
measure worst_gap [min] = max(control.staleness)

expect low_temp > 12 degC "crops never get cold"
expect hot_time < 12 h "heat exposure stays bounded despite the faults"
