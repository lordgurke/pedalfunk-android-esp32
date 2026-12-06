# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Szenario-Datei (YAML) -> Zeitleiste für its-sim.

Ein Szenario beschreibt eine aufgezeichnete Fahrt (GPX) und Fahrzeuge, die dem Rad begegnen. Die Zeitleiste
enthält alles fertig im Zeitraster: its-sim spielt sie nur noch ab.

    name: Kreisverkehr mit Radüberweg
    track: fahrt.gpx                    # relativ zur Szenario-Datei
    # … oder ohne Aufzeichnung, das Rad folgt dann wie ein Fahrzeug der Karte:
    # track: {route: [[51.2581, 7.1545], [51.2586, 7.1533]], speed: 18}
    section:                            # optional: Ausschnitt der Fahrt
      from: [51.2700, 7.2030]           # nächster Trackpunkt zu dieser Koordinate … oder start: Sekunden
      to: [51.2720, 7.2060]             # … oder end: Sekunden
    vehicles:
      - type: car                       # car, van, truck, bus, motorcycle, emergency, cyclist
        route:                          # Stützpunkte; dazwischen folgt das Fahrzeug der Straße
          - [51.2701, 7.2040]
          - [51.2709, 7.2043]
        speed: 30                       # km/h
        follow_roads: true              # false: gerade Linien zwischen den Stützpunkten
        trigger: {meet: 0}              # oder {ego_distance: 80} oder {time: 12}
        yield_to_ego: false             # true: bremst und hält vor dem Weg des Rads
        indicators: true                # false: blinkt nicht (sonst rechts vor der Ausfahrt aus einem Kreisverkehr)
        from_standstill: false          # true: steht ab Szenario-Beginn sichtbar am Startpunkt und fährt dann an
        acceleration: 1.5               # m/s², wie zügig es anfährt
        ego_reaction: {after: 1.5, deceleration: 4.5}   # optional: Das Rad bremst so lange nach dem Losfahren
                                        # des Fahrzeugs voll, lässt es durch und fährt dann weiter
    traffic_lights:
      - position: [51.2712, 7.2051]     # Haltlinie
        cycle: {green: 20, amber: 3, red: 30, red_amber: 1}
        at_arrival: {state: red, remaining: 8}   # oder offset: Sekunden im Umlauf bei Szenario-Beginn
        countdown: exact                # exact, minimum (its-rx zeigt "≥") oder none
        heading: 240                    # optional: Fahrtrichtung der Zufahrt; sonst der Kurs des Rads dort
        maneuvers: [straight]           # optional: left, straight, right
"""
import os

import yaml

import gpx
import vehicle as vehicle_model
from geometry import LocalFrame, distance
from roadgraph import RoadGraph, RouteError, read_lines

FORMAT_VERSION = 1
EGO_INTERVAL = 0.2
MAX_SCENARIO_BYTES = 1024 * 1024
MAX_VEHICLES = 32
MAX_WAYPOINTS = 64
MAX_SPEED_KMH = 200.0
MAX_BIKE_SPEED_KMH = 60.0
# Das Rad fährt auf Straßen mit Gegenverkehr so weit rechts der Mitte (Radwege und Einbahnstraßen: auf der Linie)
BIKE_LANE_OFFSET_METERS = 2.0
# Karte um die Stützpunkte herum laden
MAP_MARGIN_METERS = 250.0
FIRST_STATION_ID = 900_001
FIRST_LIGHT_STATION_ID = 910_001
MAX_TRAFFIC_LIGHTS = 16
# Reihenfolge der Phasen im Umlauf; Namen in der Szenario-Datei -> Namen in der Zeitleiste
PHASES = (("green", "green"), ("amber", "amber"), ("red", "red"), ("red_amber", "red-amber"))
# So nah muss die Fahrt des Rads an der Haltlinie vorbeiführen
LIGHT_REACH_METERS = 40.0


class ScenarioError(ValueError):
    pass


def _coordinate(value, what):
    if (not isinstance(value, (list, tuple)) or len(value) != 2
            or not all(isinstance(part, (int, float)) and not isinstance(part, bool) for part in value)):
        raise ScenarioError(f"{what}: erwartet wird [Breite, Länge]")
    latitude, longitude = float(value[0]), float(value[1])
    if not (-90.0 <= latitude <= 90.0 and -180.0 <= longitude <= 180.0):
        raise ScenarioError(f"{what}: Koordinate außerhalb des gültigen Bereichs")
    return latitude, longitude


def _number(value, what, minimum, maximum):
    if not isinstance(value, (int, float)) or isinstance(value, bool) or not minimum <= value <= maximum:
        raise ScenarioError(f"{what}: Zahl zwischen {minimum} und {maximum} erwartet")
    return float(value)


def load(path):
    """Szenario-Datei lesen und prüfen; liefert (Beschreibung, Verzeichnis der Datei)"""
    with open(path, "rb") as source:
        data = source.read(MAX_SCENARIO_BYTES + 1)
    if len(data) > MAX_SCENARIO_BYTES:
        raise ScenarioError("Szenario-Datei ist zu groß")
    try:
        document = yaml.safe_load(data)
    except yaml.YAMLError as error:
        raise ScenarioError(f"Szenario-Datei ist kein gültiges YAML: {error}") from error
    if not isinstance(document, dict):
        raise ScenarioError("Szenario-Datei: oberste Ebene muss ein Verzeichnis von Schlüsseln sein")

    name = document.get("name")
    if not isinstance(name, str) or not 1 <= len(name.strip()) <= 60:
        raise ScenarioError("name: Text mit 1 bis 60 Zeichen erwartet")
    track = document.get("track")
    if isinstance(track, dict):
        if set(track) - {"route", "speed", "follow_roads"}:
            raise ScenarioError("track: erlaubt sind route, speed, follow_roads")
        route = track.get("route")
        if not isinstance(route, list) or not 2 <= len(route) <= MAX_WAYPOINTS:
            raise ScenarioError(f"track.route: 2 bis {MAX_WAYPOINTS} Stützpunkte erwartet")
        if not isinstance(track.get("follow_roads", True), bool):
            raise ScenarioError("track.follow_roads: true oder false erwartet")
        track = {
            "route": [_coordinate(point, "track.route") for point in route],
            "speed": _number(track.get("speed", 18), "track.speed", 3, MAX_BIKE_SPEED_KMH) / 3.6,
            "follow_roads": track.get("follow_roads", True),
        }
        if document.get("section"):
            raise ScenarioError("section: nur zusammen mit einer GPX-Datei")
    # Nur ein Dateiname neben der Szenario-Datei – kein Pfad nach außen
    elif not isinstance(track, str) or os.path.basename(track) != track or not track.lower().endswith(".gpx"):
        raise ScenarioError("track: Name einer GPX-Datei im Verzeichnis der Szenario-Datei oder {route, speed} erwartet")

    section = document.get("section") or {}
    if not isinstance(section, dict) or set(section) - {"from", "to", "start", "end"}:
        raise ScenarioError("section: erlaubt sind from, to, start, end")
    parsed_section = {
        "start_near": _coordinate(section["from"], "section.from") if "from" in section else None,
        "end_near": _coordinate(section["to"], "section.to") if "to" in section else None,
        "start": _number(section["start"], "section.start", 0, 86_400) if "start" in section else None,
        "end": _number(section["end"], "section.end", 0, 86_400) if "end" in section else None,
    }

    vehicles = document.get("vehicles") or []
    if not isinstance(vehicles, list) or len(vehicles) > MAX_VEHICLES:
        raise ScenarioError(f"vehicles: Liste mit höchstens {MAX_VEHICLES} Einträgen erwartet")
    parsed_vehicles = []
    for number, entry in enumerate(vehicles, start=1):
        what = f"vehicles[{number}]"
        if not isinstance(entry, dict):
            raise ScenarioError(f"{what}: Verzeichnis von Schlüsseln erwartet")
        unknown = set(entry) - {"type", "route", "speed", "follow_roads", "trigger", "yield_to_ego", "name",
                                "from_standstill", "acceleration", "ego_reaction", "indicators"}
        if unknown:
            raise ScenarioError(f"{what}: unbekannte Schlüssel {sorted(unknown)}")
        kind = entry.get("type", "car")
        if kind not in vehicle_model.VEHICLE_TYPES:
            raise ScenarioError(f"{what}.type: erlaubt sind {sorted(vehicle_model.VEHICLE_TYPES)}")
        route = entry.get("route")
        if not isinstance(route, list) or not 2 <= len(route) <= MAX_WAYPOINTS:
            raise ScenarioError(f"{what}.route: 2 bis {MAX_WAYPOINTS} Stützpunkte erwartet")
        trigger = entry.get("trigger", {"meet": 0})
        if not isinstance(trigger, dict) or len(trigger) != 1 or set(trigger) - {"meet", "ego_distance", "time"}:
            raise ScenarioError(f"{what}.trigger: genau eines von meet, ego_distance, time erwartet")
        key, value = next(iter(trigger.items()))
        limits = {"meet": (-120, 120), "ego_distance": (1, 2000), "time": (0, 86_400)}[key]
        reaction = entry.get("ego_reaction")
        if reaction is not None:
            if not isinstance(reaction, dict) or set(reaction) - {"after", "deceleration"}:
                raise ScenarioError(f"{what}.ego_reaction: erlaubt sind after und deceleration")
            reaction = {
                "after": _number(reaction.get("after", 1.5), f"{what}.ego_reaction.after", 0, 30),
                "deceleration": _number(reaction.get("deceleration", 4.5), f"{what}.ego_reaction.deceleration", 0.5, 9),
            }
            if entry.get("yield_to_ego", False):
                raise ScenarioError(f"{what}: ego_reaction und yield_to_ego schließen sich aus – einer von beiden gibt nach")
        if not isinstance(entry.get("indicators", True), bool):
            raise ScenarioError(f"{what}.indicators: true oder false erwartet")
        for flag in ("follow_roads", "yield_to_ego", "from_standstill"):
            if not isinstance(entry.get(flag, False), bool):
                raise ScenarioError(f"{what}.{flag}: true oder false erwartet")
        parsed_vehicles.append({
            "name": str(entry.get("name", f"{kind} {number}"))[:40],
            "type": kind,
            "route": [_coordinate(point, f"{what}.route") for point in route],
            "speed": _number(entry.get("speed", 30), f"{what}.speed", 1, MAX_SPEED_KMH) / 3.6,
            "follow_roads": entry.get("follow_roads", True),
            "trigger": {key: _number(value, f"{what}.trigger.{key}", *limits)},
            "yield_to_ego": entry.get("yield_to_ego", False),
            "from_standstill": entry.get("from_standstill", False),
            "indicators": entry.get("indicators", True),
            "acceleration": _number(entry.get("acceleration", vehicle_model.ACCELERATION), f"{what}.acceleration", 0.3, 6),
            "ego_reaction": reaction,
        })
    lights = document.get("traffic_lights") or []
    if not isinstance(lights, list) or len(lights) > MAX_TRAFFIC_LIGHTS:
        raise ScenarioError(f"traffic_lights: Liste mit höchstens {MAX_TRAFFIC_LIGHTS} Einträgen erwartet")
    parsed_lights = []
    for number, entry in enumerate(lights, start=1):
        what = f"traffic_lights[{number}]"
        if not isinstance(entry, dict):
            raise ScenarioError(f"{what}: Verzeichnis von Schlüsseln erwartet")
        unknown = set(entry) - {"name", "position", "heading", "maneuvers", "cycle", "countdown", "offset", "at_arrival"}
        if unknown:
            raise ScenarioError(f"{what}: unbekannte Schlüssel {sorted(unknown)}")
        cycle = entry.get("cycle")
        if not isinstance(cycle, dict) or set(cycle) - {key for key, _name in PHASES} or not {"green", "red"} <= set(cycle):
            raise ScenarioError(f"{what}.cycle: green und red sind Pflicht, dazu amber und red_amber")
        phases = [[name, _number(cycle[key], f"{what}.cycle.{key}", 0.5, 600)] for key, name in PHASES if key in cycle]
        countdown = entry.get("countdown", "exact")
        if countdown not in ("exact", "minimum", "none"):
            raise ScenarioError(f"{what}.countdown: exact, minimum oder none erwartet")
        maneuvers = entry.get("maneuvers", ["straight"])
        if (not isinstance(maneuvers, list) or not maneuvers or len(set(maneuvers)) != len(maneuvers)
                or set(maneuvers) - {"left", "straight", "right"}):
            raise ScenarioError(f"{what}.maneuvers: Liste aus left, straight, right erwartet")
        if "offset" in entry and "at_arrival" in entry:
            raise ScenarioError(f"{what}: entweder offset oder at_arrival")
        arrival = entry.get("at_arrival")
        if arrival is not None:
            if not isinstance(arrival, dict) or set(arrival) - {"state", "remaining"} or arrival.get("state") not in cycle:
                raise ScenarioError(f"{what}.at_arrival: state (eine Phase des Umlaufs) und remaining erwartet")
            arrival = {"state": dict(PHASES)[arrival["state"]],
                       "remaining": _number(arrival.get("remaining", 5), f"{what}.at_arrival.remaining", 0, 600)}
            if arrival["remaining"] > dict(phases)[arrival["state"]]:
                raise ScenarioError(f"{what}.at_arrival.remaining: länger als die Phase dauert")
        parsed_lights.append({
            "name": str(entry.get("name", f"Ampel {number}"))[:40],
            "position": _coordinate(entry.get("position"), f"{what}.position"),
            "heading": _number(entry["heading"], f"{what}.heading", 0, 360) % 360.0 if "heading" in entry else None,
            "maneuvers": maneuvers,
            "cycle": phases,
            "countdown": countdown,
            "offset": _number(entry.get("offset", 0), f"{what}.offset", 0, 86_400),
            "at_arrival": arrival,
        })
    return {"name": name.strip(), "track": track, "section": parsed_section, "vehicles": parsed_vehicles,
            "traffic_lights": parsed_lights}, os.path.dirname(os.path.abspath(path))


def light_state(cycle, offset, seconds):
    """(Phase, Restzeit) einer Ampel zur Szenario-Zeit"""
    position = (seconds + offset) % sum(duration for _name, duration in cycle)
    for name, duration in cycle:
        if position < duration:
            return name, duration - position
        position -= duration
    return cycle[0][0], cycle[0][1]


def _plan_light(entry, frame, ego_track, ego):
    """Ampel der Zeitleiste und ihr Bericht: wann das Rad dort ist und was sie dann zeigt"""
    stop_line = frame.to_local(*entry["position"])
    arrival_time, arrival_position = min(ego_track, key=lambda point: distance(point[1], stop_line))
    if distance(arrival_position, stop_line) > LIGHT_REACH_METERS:
        raise ScenarioError(f"{entry['name']}: Die Fahrt des Rads führt nicht an der Haltlinie vorbei "
                            f"(nächster Punkt {distance(arrival_position, stop_line):.0f} m entfernt)")
    heading = entry["heading"]
    if heading is None:
        heading = ego[min(int(arrival_time / EGO_INTERVAL), len(ego) - 1)][2]

    total = sum(duration for _name, duration in entry["cycle"])
    offset = entry["offset"] % total
    if entry["at_arrival"]:
        # Stelle im Umlauf, an der die gewünschte Phase noch `remaining` Sekunden dauert
        position = 0.0
        for name, duration in entry["cycle"]:
            if name == entry["at_arrival"]["state"]:
                position += duration - entry["at_arrival"]["remaining"]
                break
            position += duration
        offset = (position - arrival_time) % total
    state, remaining = light_state(entry["cycle"], offset, arrival_time)
    report = {"name": entry["name"], "arrival": round(arrival_time, 1), "state": state, "remaining": round(remaining, 1)}
    return {
        "position": [round(value, 7) for value in entry["position"]],
        "heading": round(heading % 360.0, 1),
        "maneuvers": entry["maneuvers"],
        "cycle": entry["cycle"],
        "countdown": entry["countdown"],
        "offset": round(offset, 2),
    }, report


# So zügig fährt das Rad nach einer Vollbremsung wieder an
EGO_RESTART_ACCELERATION = 1.2


def apply_ego_reaction(ego, brake_time, release_time, deceleration):
    """
    Fahrt des Rads mit einer Vollbremsung: ab brake_time voll verzögern, stehen bleiben bis release_time, wieder
    anfahren und die ursprüngliche Fahrt fortsetzen – auf demselben Weg, nur später.

    @param ego [(Position, Tempo, Kurs), ...] im Raster EGO_INTERVAL
    @return (neue Samples, Bericht) – der Bericht nennt, wann das Rad steht, wieder fährt und wie viel später es ist
    """
    interval = EGO_INTERVAL
    count = len(ego)
    arcs = [0.0]
    for (a, _speed_a, _heading_a), (b, _speed_b, _heading_b) in zip(ego, ego[1:]):
        arcs.append(arcs[-1] + distance(a, b))

    def state_at(arc):
        """(Position, Kurs, ursprüngliches Tempo, ursprüngliche Zeit) an der Weglänge `arc`"""
        low, high = 0, count - 1
        while high - low > 1:
            middle = (low + high) // 2
            if arcs[middle] <= arc:
                low = middle
            else:
                high = middle
        span = arcs[high] - arcs[low]
        fraction = max(0.0, min(1.0, (arc - arcs[low]) / span)) if span > 0.0 else 0.0
        a, b = ego[low][0], ego[high][0]
        position = (a[0] + (b[0] - a[0]) * fraction, a[1] + (b[1] - a[1]) * fraction)
        nearest = high if fraction >= 0.5 else low
        return position, ego[nearest][2], ego[nearest][1], (low + fraction) * interval

    result = []
    report = {"brake": round(brake_time, 1)}
    phase = "follow"
    shift = 0.0
    reacted = False
    arc = speed = 0.0
    step = 0
    max_steps = count + int(600 / interval)
    while step < max_steps:
        time = step * interval
        if phase == "follow":
            original = time - shift
            index = int(round(original / interval))
            if index >= count:
                break
            if not reacted and time >= brake_time:
                reacted = True
                phase = "brake"
                arc, speed = arcs[index], ego[index][1]
            else:
                result.append(ego[index])
                step += 1
                continue
        if phase == "brake":
            speed = max(speed - deceleration * interval, 0.0)
            arc = min(arc + speed * interval, arcs[-1])
            if speed == 0.0:
                phase = "wait"
                report["stopped"] = round(time, 1)
        elif phase == "wait":
            if time >= release_time:
                phase = "resume"
                report["resumed"] = round(time, 1)
        elif phase == "resume":
            speed += EGO_RESTART_ACCELERATION * interval
            arc = min(arc + speed * interval, arcs[-1])
        position, heading, original_speed, original_time = state_at(arc)
        if phase == "resume" and (speed >= original_speed or arc >= arcs[-1]):
            # Eingeholt: ab hier wieder die ursprüngliche Fahrt, um die verlorene Zeit später
            phase = "follow"
            shift = time - original_time
            speed = original_speed
            report["delay"] = round(shift, 1)
        result.append((position, speed, heading))
        step += 1
    report.setdefault("delay", round(max(len(result) - count, 0) * interval, 1))
    return result, report


def _route_on_map(waypoints, frame, map_path, maximum_kind, what):
    """Stützpunkte (lokal) über die Karte verbinden; liefert (Punkte, einbahn)"""
    if not map_path:
        raise ScenarioError(f"{what}: follow_roads braucht die Straßenkarte (--map)")
    margin = MAP_MARGIN_METERS
    corners = [frame.to_geo((min(p[0] for p in waypoints) - margin, min(p[1] for p in waypoints) - margin)),
               frame.to_geo((max(p[0] for p in waypoints) + margin, max(p[1] for p in waypoints) + margin))]
    try:
        lines = [(kind, flags, [frame.to_local(latitude, longitude) for latitude, longitude in line])
                 for kind, flags, line in read_lines(map_path, corners[0][0], corners[0][1], corners[1][0], corners[1][1])]
        return RoadGraph(lines, maximum_kind, waypoints).route_details()
    except OSError as error:
        raise ScenarioError(f"Straßenkarte nicht lesbar: {error.strerror}") from error
    except RouteError as error:
        raise ScenarioError(f"{what}: {error}") from error


def _ride_from_route(track, map_path):
    """
    Fahrt des Rads ohne Aufzeichnung: entlang der Karte mit Wunschtempo, in Kurven langsamer.

    @return (Bezugssystem, [(t, Position), ...], Samples im Raster EGO_INTERVAL, Drehraten)
    """
    frame = LocalFrame(*track["route"][0])
    waypoints = [frame.to_local(latitude, longitude) for latitude, longitude in track["route"]]
    oneway = None
    if track["follow_roads"]:
        # Das Rad darf auch Rad- und Feldwege benutzen
        waypoints, oneway, _roundabout = _route_on_map(waypoints, frame, map_path, 3, "track")
    try:
        path = vehicle_model.build_path(waypoints, oneway, 0.0 if oneway is None else BIKE_LANE_OFFSET_METERS)
        limits = vehicle_model.speed_limits(path, track["speed"])
        states = vehicle_model.simulate(path, limits, track["speed"])
    except vehicle_model.VehicleError as error:
        raise ScenarioError(f"track: {error}") from error
    samples = vehicle_model.to_samples(path, states)
    ego_track = [(time, sample[0]) for (time, _position, _speed), sample in zip(states, samples)]
    step = int(round(EGO_INTERVAL / vehicle_model.SAMPLE_INTERVAL))
    ego = [(sample[0], sample[2], sample[1]) for sample in samples[::step]]
    return frame, ego_track, ego, gpx.yaw_rates([sample[2] for sample in ego], EGO_INTERVAL)


def compile_scenario(path, map_path=None):
    """
    @return (Zeitleiste als JSON-taugliches Verzeichnis, Bericht je Fahrzeug, Bericht je Ampel)
    """
    description, directory = load(path)
    if isinstance(description["track"], dict):
        frame, ego_track, ego, ego_rates = _ride_from_route(description["track"], map_path)
    else:
        try:
            points = gpx.cut_section(gpx.load_gpx(os.path.join(directory, description["track"])), **description["section"])
        except OSError as error:
            raise ScenarioError(f"GPX-Datei nicht lesbar: {error.strerror}") from error
        frame = LocalFrame(points[0][1], points[0][2])
        ego_track = gpx.to_local_track(points, frame)
        ego = gpx.ego_samples(ego_track, EGO_INTERVAL)
        ego_rates = gpx.yaw_rates([sample[2] for sample in ego], EGO_INTERVAL)

    timeline = {"version": FORMAT_VERSION, "name": description["name"], "vehicles": []}

    reports = []
    for number, entry in enumerate(description["vehicles"]):
        waypoints = [frame.to_local(latitude, longitude) for latitude, longitude in entry["route"]]
        oneway = None
        zones = []
        if entry["follow_roads"]:
            waypoints, oneway, roundabout = _route_on_map(
                waypoints, frame, map_path, 3 if entry["type"] == "cyclist" else 2, entry["name"])
            if entry["indicators"]:
                zones = vehicle_model.roundabout_exit_zones(waypoints, roundabout)
        elif distance(waypoints[0], waypoints[-1]) <= 0.0:
            raise ScenarioError(f"{entry['name']}: Start und Ziel liegen an derselben Stelle")

        station_type, length, width = vehicle_model.VEHICLE_TYPES[entry["type"]]
        try:
            path = vehicle_model.build_path(waypoints, oneway, 0.0 if oneway is None else vehicle_model.LANE_OFFSET_METERS)
            start, samples, report = vehicle_model.plan(
                path, entry["speed"], ego_track, entry["trigger"], entry["yield_to_ego"],
                from_standstill=entry["from_standstill"], acceleration=entry["acceleration"], length=length)
        except vehicle_model.VehicleError as error:
            raise ScenarioError(f"{entry['name']}: {error}") from error
        blinking = vehicle_model.indicators(report.pop("states"), zones)
        report["indicates"] = any(blinking)
        if entry["from_standstill"]:
            # Steht von Anfang an sichtbar am Startpunkt
            waiting = int(round(start / vehicle_model.SAMPLE_INTERVAL))
            samples = [(samples[0][0], samples[0][1], 0.0, 0.0, 0.0, False, False)] * waiting + samples
            blinking = [vehicle_model.INDICATOR_NONE] * waiting + blinking
            report["moves_at"] = report["start"]
            start = 0.0
        if entry["ego_reaction"]:
            if not report["crosses_ego"]:
                raise ScenarioError(f"{entry['name']}: ego_reaction braucht ein Fahrzeug, das den Weg des Rads kreuzt")
            # Das Rad bremst für dieses Fahrzeug; alles Spätere im Szenario richtet sich nach der neuen Fahrt
            ego, reaction = apply_ego_reaction(
                ego, report["start"] + entry["ego_reaction"]["after"], report["cleared_crossing"] + 0.5,
                entry["ego_reaction"]["deceleration"])
            ego_track = [(index * EGO_INTERVAL, sample[0]) for index, sample in enumerate(ego)]
            ego_rates = gpx.yaw_rates([sample[2] for sample in ego], EGO_INTERVAL)
            report["ego_reaction"] = reaction
        report["name"] = entry["name"]
        report["path_length"] = round(sum(distance(a, b) for a, b in zip(path, path[1:])))
        reports.append(report)
        timeline["vehicles"].append({
            "stationId": FIRST_STATION_ID + number,
            "stationType": station_type,
            "emergency": entry["type"] == "emergency",
            "length": length,
            "width": width,
            "start": round(start, 2),
            "interval": vehicle_model.SAMPLE_INTERVAL,
            # Breite, Länge, Kurs, Tempo m/s, Beschleunigung m/s², Drehrate °/s, Bremse, Gas, Blinker (0 aus, 1 links, 2 rechts)
            "samples": [[*(round(value, 7) for value in frame.to_geo(position)), round(heading, 1), round(speed, 2),
                         round(acceleration, 1), round(yaw_rate, 1), int(brake), int(gas), indicator]
                        for (position, heading, speed, acceleration, yaw_rate, brake, gas), indicator in zip(samples, blinking)],
        })

    timeline["duration"] = round(ego_track[-1][0], 1)
    timeline["ego"] = {
        "interval": EGO_INTERVAL,
        # Breite, Länge, Tempo m/s, Kurs, Drehrate
        "samples": [[*(round(value, 7) for value in frame.to_geo(position)), round(speed, 2), round(heading, 1),
                     round(rate, 1)] for (position, speed, heading), rate in zip(ego, ego_rates)],
    }

    light_reports = []
    timeline["trafficLights"] = []
    for number, entry in enumerate(description["traffic_lights"]):
        light, report = _plan_light(entry, frame, ego_track, ego)
        light["stationId"] = FIRST_LIGHT_STATION_ID + number
        light["intersectionId"] = number + 1
        timeline["trafficLights"].append(light)
        light_reports.append(report)
    return timeline, reports, light_reports
