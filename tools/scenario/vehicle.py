# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Fahrzeug der Simulation: Weg, Fahrprofil und Zeitpunkt des Losfahrens.

Das Ergebnis ist eine fertige Zeitreihe im Raster der CAMs. Die Fahrt des Rads steht vorab fest
(GPX-Aufzeichnung), deshalb lässt sich auch das Bremsen vor dem Rad vorausberechnen.
"""
import math

from geometry import (angle_difference, bearing, cumulative_lengths, distance, offset_right, point_at, resample,
                      segment_intersection, smooth)

# Stationstyp (ETSI) und übliche Maße: Länge, Breite in Metern
VEHICLE_TYPES = {
    "car": (5, 4.6, 1.85),
    "van": (7, 6.0, 2.1),
    "truck": (8, 12.0, 2.55),
    "bus": (6, 12.0, 2.55),
    "motorcycle": (4, 2.2, 0.9),
    "emergency": (10, 6.5, 2.3),
    "cyclist": (2, 1.9, 0.7),
}

SAMPLE_INTERVAL = 0.1
PATH_SPACING = 0.5
# Ecken des Kartenwegs über diese Strecke ausrunden, in zwei Durchgängen: Der erste macht aus der Ecke einen Bogen,
# der zweite glättet dessen Anfang und Ende. Ein Kreisverkehr ist in der Karte ein Vieleck mit 10 m Kantenlänge –
# mit kürzerem Fenster bliebe jede Ecke als kleine Kurve stehen, vor der das Fahrzeug anbremst.
CORNER_SMOOTHING_METERS = 9.0
# Krümmung über diese Strecke vor und hinter dem Punkt bestimmen
CURVATURE_REACH_METERS = 5.0
# Fahrzeuge fahren rechts der Straßenmitte (Einbahnstraßen und Kreisverkehre: auf der Linie)
LANE_OFFSET_METERS = 1.6
LATERAL_ACCELERATION = 2.0
ACCELERATION = 1.5
DECELERATION = 2.0
BRAKE_PEDAL_THRESHOLD = 0.3
# Kurz vor der Haltestelle und fast stehend: anhalten
STOP_SNAP_METERS = 0.15
STOP_SNAP_SPEED = 0.25
MAX_DURATION_SECONDS = 900.0


class VehicleError(ValueError):
    pass


def build_path(points, oneway=None, lane_offset=LANE_OFFSET_METERS):
    """Fahrlinie in dichtem Punktraster: nach rechts versetzt, Ecken ausgerundet"""
    if oneway is None:
        oneway = [True] * len(points)
    amounts = []
    for index in range(len(points)):
        before = oneway[max(index - 1, 0)]
        after = oneway[index]
        amounts.append(0.0 if before and after else lane_offset if not before and not after else lane_offset / 2.0)
    shifted = offset_right(points, amounts)
    dense = resample(shifted, PATH_SPACING)
    radius = int(round(CORNER_SMOOTHING_METERS / 2.0 / PATH_SPACING))
    # Nach dem Glätten liegen die Punkte in Kurven dichter – wieder auf festen Abstand bringen
    return resample(smooth(smooth(dense, radius), radius), PATH_SPACING)


def speed_limits(path, cruise_speed, acceleration=ACCELERATION):
    """
    Höchsttempo je Punkt der Fahrlinie: Wunschtempo, in Kurven durch die Querbeschleunigung begrenzt,
    dazwischen mit den Brems- und Beschleunigungsgrenzen verbunden.
    """
    count = len(path)
    lengths = cumulative_lengths(path)
    limits = [cruise_speed] * count
    # Krümmung über ein paar Meter mitteln, sonst bremst jeder Rundungssprung
    reach = max(1, int(round(CURVATURE_REACH_METERS / PATH_SPACING)))
    for index in range(reach, count - reach):
        turn = abs(angle_difference(bearing(path[index], path[index + reach]), bearing(path[index - reach], path[index])))
        span = lengths[index + reach] - lengths[index - reach]
        if turn > 0.5 and span > 0.0:
            curvature = math.radians(turn) / (span / 2.0)
            limits[index] = min(limits[index], math.sqrt(LATERAL_ACCELERATION / curvature))
    for index in range(count - 2, -1, -1):
        step = lengths[index + 1] - lengths[index]
        limits[index] = min(limits[index], math.sqrt(limits[index + 1] ** 2 + 2.0 * DECELERATION * step))
    for index in range(1, count):
        step = lengths[index] - lengths[index - 1]
        limits[index] = min(limits[index], math.sqrt(limits[index - 1] ** 2 + 2.0 * acceleration * step))
    return limits


def find_conflict(path, ego_track):
    """
    Erste Stelle, an der die Fahrlinie den Weg des Rads kreuzt.

    @param ego_track [(t, (Ost, Nord)), ...]
    @return (Weglänge auf der Fahrlinie, Zeitpunkt des Rads dort) oder None
    """
    lengths = cumulative_lengths(path)
    # Grobes Raster der Fahrlinie reicht und spart Rechenzeit
    stride = max(1, int(round(2.0 / PATH_SPACING)))
    indices = list(range(0, len(path), stride))
    if indices[-1] != len(path) - 1:
        indices.append(len(path) - 1)
    for first, second in zip(indices, indices[1:]):
        a1, a2 = path[first], path[second]
        for (time_a, b1), (time_b, b2) in zip(ego_track, ego_track[1:]):
            if distance(b1, b2) <= 0.0:
                continue
            crossing = segment_intersection(a1, a2, b1, b2)
            if crossing:
                return (lengths[first] + (lengths[second] - lengths[first]) * crossing[0],
                        time_a + (time_b - time_a) * crossing[1])
    return None


def simulate(path, limits, initial_speed, stop_position=None, release_time=None, start_time=0.0, acceleration=ACCELERATION):
    """
    Fahrt entlang der Fahrlinie im Zeitraster.

    Mit stop_position/release_time hält das Fahrzeug vor dieser Stelle, solange release_time nicht erreicht ist.
    @return [(t, Weglänge, Tempo), ...] ab start_time bis zum Ende der Fahrlinie
    """
    lengths = cumulative_lengths(path)
    total = lengths[-1]
    position = 0.0
    speed = min(initial_speed, limits[0])
    time = start_time
    states = [(time, position, speed)]
    index = 0
    while position < total and time - start_time < MAX_DURATION_SECONDS:
        while index + 1 < len(lengths) and lengths[index + 1] <= position:
            index += 1
        allowed = limits[min(index + 1, len(limits) - 1)]
        if stop_position is not None and time < release_time:
            # Bremskurve, die an der Haltestelle bei 0 endet – gerechnet für das Ende dieses Zeitschritts,
            # sonst käme das Fahrzeug im Raster zu schnell an und müsste zuletzt hart anhalten
            remaining = stop_position - position - speed * SAMPLE_INTERVAL
            allowed = min(allowed, math.sqrt(2.0 * DECELERATION * remaining) if remaining > 0.0 else 0.0)
        target = min(allowed, speed + acceleration * SAMPLE_INTERVAL)
        # Stärker als die Bremsgrenze wird nicht verzögert – die Grenzen oben sind dazu passend gebaut
        target = max(target, speed - DECELERATION * 1.5 * SAMPLE_INTERVAL, 0.0)
        step = (speed + target) / 2.0 * SAMPLE_INTERVAL
        if stop_position is not None and time < release_time and position <= stop_position:
            remaining = stop_position - position
            # Die Bremskurve nähert sich der Haltestelle im Zeitraster nur an: das letzte Stück wird angehalten
            if step >= remaining or (remaining < STOP_SNAP_METERS and target < STOP_SNAP_SPEED):
                step, target = remaining, 0.0
        position += step
        speed = target
        time += SAMPLE_INTERVAL
        states.append((time, min(position, total), speed))
    return states


def free_travel_time(path, limits, initial_speed, position, acceleration=ACCELERATION):
    """Fahrzeit bis zur Weglänge `position` ohne Halt"""
    for time, travelled, _speed in simulate(path, limits, initial_speed, acceleration=acceleration):
        if travelled >= position:
            return time
    raise VehicleError("Die Kreuzungsstelle liegt hinter dem Ende des Fahrzeugwegs")


def to_samples(path, states):
    """Zeitreihe [(Position, Kurs, Tempo, Beschleunigung, Drehrate, Bremse, Gas), ...] im Raster SAMPLE_INTERVAL"""
    lengths = cumulative_lengths(path)
    samples = []
    previous_heading = None
    previous_speed = None
    for _time, position, speed in states:
        here = point_at(path, lengths, position)
        ahead = point_at(path, lengths, min(position + 1.0, lengths[-1]))
        behind = point_at(path, lengths, max(position - 1.0, 0.0))
        heading = bearing(behind, ahead) if distance(behind, ahead) > 0.0 else (previous_heading or 0.0)
        acceleration = 0.0 if previous_speed is None else (speed - previous_speed) / SAMPLE_INTERVAL
        # ETSI: positiv = gegen den Uhrzeigersinn
        yaw_rate = 0.0 if previous_heading is None else -angle_difference(heading, previous_heading) / SAMPLE_INTERVAL
        samples.append((here, heading, speed, acceleration, yaw_rate,
                        acceleration < -BRAKE_PEDAL_THRESHOLD, acceleration > BRAKE_PEDAL_THRESHOLD))
        previous_heading, previous_speed = heading, speed
    return samples


INDICATOR_NONE = 0
INDICATOR_LEFT = 1
INDICATOR_RIGHT = 2
# Vor der Ausfahrt aus dem Kreisverkehr so früh blinken und danach noch so weit
INDICATOR_BEFORE_EXIT_METERS = 12.0
INDICATOR_AFTER_EXIT_METERS = 8.0


def roundabout_exit_zones(points, roundabout):
    """
    Strecken, auf denen ein Fahrzeug rechts blinkt: kurz vor bis kurz nach jeder Ausfahrt aus einem Kreisverkehr.

    @param points      Stützpunkte des Wegs
    @param roundabout  roundabout[i]: Der Abschnitt ab Punkt i gehört zu einem Kreisverkehr
    @return [(Weglänge von, Weglänge bis, Blinker), ...]
    """
    lengths = cumulative_lengths(points)
    zones = []
    for index in range(1, len(points) - 1):
        if roundabout[index - 1] and not roundabout[index]:
            zones.append((lengths[index] - INDICATOR_BEFORE_EXIT_METERS, lengths[index] + INDICATOR_AFTER_EXIT_METERS, INDICATOR_RIGHT))
    return zones


def indicators(states, zones):
    """Blinker je Zeitschritt (INDICATOR_*) nach der zurückgelegten Weglänge"""
    result = []
    for _time, position, _speed in states:
        result.append(next((side for start, end, side in zones if start <= position <= end), INDICATOR_NONE))
    return result


def plan(path, cruise_speed, ego_track, trigger, yield_to_ego, stop_gap=4.0, release_delay=1.5,
         from_standstill=False, acceleration=ACCELERATION, length=4.6):
    """
    Legt fest, wann das Fahrzeug losfährt und wie es fährt.

    from_standstill: fährt aus dem Stand an statt mit Wunschtempo zu erscheinen
    length: Fahrzeuglänge, für den Zeitpunkt, an dem es die Kreuzungsstelle geräumt hat

    trigger: {"meet": Sekunden}        – so starten, dass es `Sekunden` nach dem Rad an der Kreuzungsstelle wäre
             {"ego_distance": Meter}   – starten, sobald das Rad dem Startpunkt so nahe kommt (Luftlinie)
             {"time": Sekunden}        – fester Zeitpunkt ab Szenario-Beginn
    @return (Startzeit, Samples, Bericht)
    """
    limits = speed_limits(path, cruise_speed, acceleration)
    initial_speed = 0.0 if from_standstill else cruise_speed
    conflict = find_conflict(path, ego_track)
    report = {"crosses_ego": conflict is not None}

    if "meet" in trigger:
        if conflict is None:
            raise VehicleError("trigger.meet: Der Fahrzeugweg kreuzt den Weg des Rads nicht")
        start_time = conflict[1] + float(trigger["meet"]) - free_travel_time(path, limits, initial_speed, conflict[0], acceleration)
    elif "ego_distance" in trigger:
        reach = float(trigger["ego_distance"])
        start_time = next((time for time, position in ego_track if distance(position, path[0]) <= reach), None)
        if start_time is None:
            raise VehicleError(f"trigger.ego_distance: Das Rad kommt dem Startpunkt nie auf {reach:.0f} m nahe")
    else:
        start_time = float(trigger.get("time", 0.0))
    if start_time < 0.0:
        report["start_clamped"] = round(-start_time, 1)
        start_time = 0.0

    stop_position = release_time = None
    if yield_to_ego and conflict is not None:
        stop_position = max(conflict[0] - stop_gap, 0.0)
        release_time = conflict[1] + release_delay
    states = simulate(path, limits, initial_speed, stop_position, release_time, start_time, acceleration)

    if conflict is not None:
        arrival = next((time for time, travelled, _speed in states if travelled >= conflict[0]), None)
        report["ego_at_crossing"] = round(conflict[1], 1)
        report["vehicle_at_crossing"] = round(arrival, 1) if arrival is not None else None
        report["stopped"] = any(speed == 0.0 for _time, _travelled, speed in states[2:-1])
        # Heck hat die Kreuzungsstelle hinter sich (Bezugspunkt ist die Front)
        report["cleared_crossing"] = next(
            (round(time, 1) for time, travelled, _speed in states if travelled >= conflict[0] + length), round(states[-1][0], 1))
        # Langsamstes Tempo vor der Kreuzungsstelle: zeigt, wie stark das Fahrzeug für das Rad gebremst hat
        # Gemessen ab dem schnellsten Moment: Anfahren aus dem Stand ist kein Bremsen
        before = [speed for _time, travelled, speed in states if travelled <= conflict[0]]
        before = before[before.index(max(before)):] if before else before
        report["slowest_before_crossing"] = round(min(before), 1) if before else None
    report["cruise"] = cruise_speed
    report["start"] = round(start_time, 1)
    report["end"] = round(states[-1][0], 1)
    report["states"] = states
    return start_time, to_samples(path, states), report
