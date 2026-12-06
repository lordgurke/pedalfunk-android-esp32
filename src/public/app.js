// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

'use strict';

/*
 * Anzeige für its-rx – Lagebild mit Symbolen.
 *
 * Protokoll (WebSocket /ws, JSON, Server -> Client):
 * {
 *   type: "situation",
 *   level: "none" | "caution" | "danger",
 *   ego: { fix, moving, lat, lon, speed, heading, cycleTrack, yawRate },
 *   objects: [{ id, type, distance, bearing, relativeBearing, speed, heading,
 *               level, timeToConflict, closestDistance, lightBar, siren, age,
 *               acceleration, brake, gas, reversing, indicatorLeft, indicatorRight,
 *               length?, width?, wideOncoming }],
 *   events: [{ cause, causeCode, subCauseCode, distance, bearing, relativeBearing, age, ... }],
 *   trafficLight: null | { stationId, kind: "approach"|"crosswalk", distance,
 *                          signals: [{ maneuver: "left"|"straight"|"right", state, remaining?, minimum?, pedestrians? }] },
 *   stats: { frames, cam, denm, spatem, mapem, undecodable, routerDrops, suppressedTx }
 * }
 *
 * Alle Inhalte stammen aus Funkempfang und sind nicht vertrauenswürdig:
 * Ausgabe ausschließlich über textContent/setAttribute, nie über innerHTML.
 */

const SVG_NAMESPACE = 'http://www.w3.org/2000/svg';

const STATION_TYPE_LABELS = {
    unknown: 'Fahrzeug',
    pedestrian: 'Fußgänger',
    cyclist: 'Radfahrer',
    moped: 'Mofa',
    motorcycle: 'Motorrad',
    passengerCar: 'PKW',
    bus: 'Bus',
    lightTruck: 'Transporter',
    heavyTruck: 'LKW',
    trailer: 'Anhänger',
    specialVehicle: 'Sonderfahrzeug',
    tram: 'Tram',
    lightVruVehicle: 'E-Roller',
    animal: 'Tier',
    agricultural: 'Traktor',
    roadSideUnit: 'Straßenstation',
};

const ICON_FOR_STATION_TYPE = {
    unknown: 'car',
    passengerCar: 'car',
    specialVehicle: 'car',
    lightTruck: 'truck',
    heavyTruck: 'truck',
    trailer: 'truck',
    agricultural: 'truck',
    bus: 'bus',
    tram: 'tram',
    motorcycle: 'motorcycle',
    moped: 'motorcycle',
    cyclist: 'bicycle',
    lightVruVehicle: 'bicycle',
    pedestrian: 'pedestrian',
    animal: 'generic',
};

const CAUSE_LABELS = {
    trafficCondition: 'Stau',
    accident: 'Unfall',
    roadworks: 'Baustelle',
    detectedRoadworks: 'Baustelle',
    impassability: 'Gesperrt',
    adverseWeatherAdhesion: 'Glätte',
    aquaplaning: 'Aquaplaning',
    hazardousSurfaceCondition: 'Fahrbahnschaden',
    obstacleOnTheRoad: 'Hindernis',
    animalOnTheRoad: 'Tier',
    humanPresenceOnTheRoad: 'Personen',
    wrongWayDriving: 'Falschfahrer',
    rescueAndRecoveryWorkInProgress: 'Rettungseinsatz',
    adverseWeatherExtremeWeather: 'Unwetter',
    adverseWeatherVisibility: 'Sichtbehinderung',
    adverseWeatherPrecipitation: 'Starkregen',
    slowVehicle: 'Langsames Fzg.',
    dangerousEndOfQueue: 'Stauende',
    publicTransportVehicleApproaching: 'ÖPNV naht',
    vehicleBreakdown: 'Panne',
    postCrash: 'Unfall',
    humanProblem: 'Notfall',
    stationaryVehicle: 'Fzg. steht',
    emergencyVehicleApproaching: 'Einsatzfzg.',
    dangerousCurve: 'Kurve',
    collisionRisk: 'Kollisionsgefahr',
    signalViolation: 'Rotlichtverstoß',
    dangerousSituation: 'Gefahr',
};

const COMPASS_POINTS = ['Norden', 'Nordosten', 'Osten', 'Südosten', 'Süden', 'Südwesten', 'Westen', 'Nordwesten'];
const MAX_LIST_ENTRIES = 5;
const MAX_WARNING_ICONS = 2;
// Unkritische Fahrzeuge in der Nähe: klein und grau, damit sichtbar ist, was empfangen wird
const MAX_INFO_ICONS = 6;
// Staumeldungen im Lagebild: Autos melden sie an Ampeln häufig, mehr als ein paar überdecken das Bild
const MAX_JAM_MARKS = 3;
const JAM_CAUSES = ['trafficCondition', 'dangerousEndOfQueue'];
/*
 * Maßstab des Lagebilds: so viele Meter reichen vom Rad bis zum näheren Bildrand. Unkritische Fahrzeuge
 * außerhalb des Bilds erscheinen als Sprechblase am Rand.
 * "auto": je langsamer, desto näher – die Strecke der nächsten Sekunden, in den Grenzen von nah und weit.
 */
const MAP_RANGES = { near: 25, medium: 60, far: 150 };
const AUTO_RANGE_LOOKAHEAD_SECONDS = 8;
// Anteil, um den sich der Maßstab je Lagebild dem Ziel nähert (weich statt springend)
const RANGE_SMOOTHING = 0.12;
// Unterhalb dieser Geschwindigkeit [m/s] gibt es keine Ankunftsprognose für die Ampel
const MIN_SPEED_FOR_ARRIVAL_MPS = 1.5;
// Ab dieser Längsbeschleunigung [m/s²] gilt "wird schneller" bzw. "wird langsamer"
const TREND_THRESHOLD_MPS2 = 0.5;
const RECONNECT_MIN_MS = 500;
const RECONNECT_MAX_MS = 5000;
// Ohne Update in dieser Zeit gilt die Verbindung als tot (Server sendet alle ~200 ms)
const STALE_TIMEOUT_MS = 2000;
// Darunter wird kein Fahrtrichtungspfeil gezeichnet
const MIN_SPEED_FOR_HEADING_MPS = 0.5;

/*
 * Declutter-Mode: Bei Gelb oder Rot räumt das Lagebild auf – so nah wie möglich heran, das warnende Fahrzeug
 * an seiner wirklichen Stelle mit Scheibe darunter und seinem vorhergesagten Weg, alles andere zurückgenommen.
 * Die Haltezeit verhindert, dass kurze Hinweise die Anzeige hin- und herschalten.
 */
const DECLUTTER_HOLD_MS = 2500;
// Platz zwischen dem entferntesten gezeigten Punkt und dem Bildrand
const DECLUTTER_RANGE_MARGIN = 1.15;
// Durchmesser der Scheibe unter dem Fahrzeug, in Symbolgrößen. Sie liegt hinter allen Symbolen und ist
// durchscheinend: Sie soll den Blick führen, nicht die Lage verdecken.
const DECLUTTER_DISC_SCALE = 1.4;

// Fahrtrichtung: Pfeil (24x24) und Bezeichnung
const MANEUVERS = {
    // Fußgängerfurt: statt des Pfeils ein Fußgänger
    crosswalk: { label: 'Fußgänger', arrow: 'M12 4 a2 2 0 1 0 0.01 0 M12 8 V15 M12 10 L8 13 M12 10 L16 13 M12 15 L9 21 M12 15 L15 21' },
    left: { label: 'links', arrow: 'M18 20 V12 H7 M12 7 L7 12 L12 17' },
    straight: { label: 'geradeaus', arrow: 'M12 20 V5 M6 11 L12 5 L18 11' },
    right: { label: 'rechts', arrow: 'M6 20 V12 H17 M12 7 L17 12 L12 17' },
};

// Signalzustand: leuchtende Lampen (wie am echten Signalgeber, also auch ohne Farbe lesbar) und Bezeichnung
const SIGNAL_STATES = {
    'red': { lamps: ['red'], label: 'Rot' },
    'flashing-red': { lamps: ['red'], blink: true, label: 'Rot blinkend' },
    'red-amber': { lamps: ['red', 'amber'], label: 'Rot-Gelb' },
    'amber': { lamps: ['amber'], label: 'Gelb' },
    'amber-permissive': { lamps: ['amber'], label: 'Gelb' },
    'flashing-amber': { lamps: ['amber'], blink: true, label: 'Gelb blinkend' },
    'green': { lamps: ['green'], label: 'Grün' },
    // Bedingt verträgliches Grün: gestrichelter Ring um die Lampe, wie die gestrichelte Linie in der Kreuzungssicht
    'green-permissive': { lamps: ['green'], label: 'Grün, Vorrang beachten', permissive: true },
    'dark': { lamps: [], label: 'aus' },
    'unavailable': { lamps: [], label: 'unbekannt' },
};

/*
 * Kreuzungssicht: Farbe je Signalzustand und Rang (höher = einschränkender). Hat ein Fahrstreifen mehrere Signale,
 * bekommt seine Linie die Farbe des einschränkendsten; der Balken an der Haltlinie zeigt jedes einzeln.
 */
const JUNCTION_STATES = {
    'red': { color: 'stop', rank: 9 },
    'flashing-red': { color: 'stop', rank: 8, blink: true },
    'red-amber': { color: 'stop', rank: 7 },
    'amber': { color: 'caution', rank: 6 },
    'amber-permissive': { color: 'caution', rank: 5 },
    'flashing-amber': { color: 'caution', rank: 4, blink: true },
    'dark': { color: 'unknown', rank: 3 },
    'unavailable': { color: 'unknown', rank: 2 },
    'green-permissive': { color: 'go-permissive', rank: 1 },
    'green': { color: 'go', rank: 0 },
};
const JUNCTION_KINDS = ['motor', 'cycle', 'other', 'crosswalk'];
// Die Daten kommen aus dem Funkempfang: Grenzen gegen Unsinn
const MAX_JUNCTION_ELEMENTS = 64;
const MAX_JUNCTION_POINTS = 16;
const MAX_JUNCTION_EXTENT_METERS = 500;
// Breite des Balkens an der Haltlinie in Metern, mit Untergrenze in Pixeln (bei weitem Ausschnitt sonst unsichtbar)
const JUNCTION_BAR_METERS = { motor: 3.0, cycle: 1.6, other: 3.0 };
const JUNCTION_BAR_MIN_PIXELS = 10;
const EARTH_CIRCUMFERENCE_METERS = 40075016.686;
const METERS_PER_DEGREE_LATITUDE = EARTH_CIRCUMFERENCE_METERS / 360;

const LAMP_POSITIONS = { red: 33, amber: 47, green: 61 };
const MAX_SIGNALS = 3;
// Restzeiten darüber sind keine sinnvolle Ampelphase mehr
const MAX_REMAINING_SECONDS = 600;

const numberFormat = new Intl.NumberFormat('de-DE', { maximumFractionDigits: 1 });
const integerFormat = new Intl.NumberFormat('de-DE', { maximumFractionDigits: 0 });

const isPresent = (value) => value !== null && value !== undefined;
const clamp = (value, minimum, maximum) => Math.min(Math.max(value, minimum), maximum);
const toRadians = (degrees) => degrees * Math.PI / 180;

/*
 * Anzeige-Einstellungen. Im Browser per URL (?directions=clock&others=0),
 * in der App über window.itsBridge.configure().
 */
const displaySettings = {
    directionStyle: 'relative',
    showOthers: true,
    // Basis-URL der Kartenkacheln (<mapUrl>/<zoom>/<x>/<y>), null = keine Karte
    mapUrl: null,
    mapZoom: null,
    mapVersion: 1,
    mapRevision: 0,
    // Als was man unterwegs ist: bestimmt das Symbol in der Bildmitte
    role: 'cyclist',
    // Ausschnitt des Lagebilds: 'auto' (nach Tempo), 'near', 'medium' oder 'far'
    mapRange: 'auto',
    // Ampeln aller Zufahrten und Furten der nächsten Kreuzung ins Lagebild zeichnen
    showJunction: false,
    // Schrägansicht statt Draufsicht (Schalter im Lagebild, im Gerät gespeichert)
    perspective: false,
};

const ROLES = ['cyclist', 'car', 'pedestrian'];

function applyDisplaySettings(settings) {
    if (settings?.directionStyle === 'relative' || settings?.directionStyle === 'clock') {
        displaySettings.directionStyle = settings.directionStyle;
    }
    if (typeof settings?.showOthers === 'boolean') {
        displaySettings.showOthers = settings.showOthers;
    }
    if (typeof settings?.showJunction === 'boolean') {
        displaySettings.showJunction = settings.showJunction;
    }
    if (ROLES.includes(settings?.role)) {
        displaySettings.role = settings.role;
    }
    if (settings?.mapRange === 'auto' || Object.hasOwn(MAP_RANGES, settings?.mapRange ?? '')) {
        displaySettings.mapRange = settings.mapRange;
    }
    if (settings && 'mapUrl' in settings) {
        // Nur ein Pfad auf dem eigenen Ursprung – nie eine fremde Adresse nachladen
        const valid = typeof settings.mapUrl === 'string' && /^\/[A-Za-z0-9_\/-]{1,64}$/.test(settings.mapUrl)
            && Number.isInteger(settings.mapZoom) && settings.mapZoom >= 1 && settings.mapZoom <= 20;
        displaySettings.mapUrl = valid ? settings.mapUrl : null;
        displaySettings.mapZoom = valid ? settings.mapZoom : null;
        displaySettings.mapVersion = settings.mapVersion === 2 ? 2 : 1;
        displaySettings.mapRevision = Number.isInteger(settings.mapRevision) ? settings.mapRevision : 0;
    }
}

function describeRelativeDirection(relativeBearing) {
    if (displaySettings.directionStyle === 'clock') {
        // 12 Uhr = vorn, 3 Uhr = rechts
        const hour = Math.round(((relativeBearing % 360) + 360) % 360 / 30) % 12;
        return `auf ${hour === 0 ? 12 : hour} Uhr`;
    }
    const magnitude = Math.abs(relativeBearing);
    const side = relativeBearing < 0 ? 'links' : 'rechts';
    if (magnitude <= 30) return 'vorn';
    if (magnitude <= 60) return `vorn ${side}`;
    if (magnitude <= 120) return side;
    if (magnitude <= 150) return `hinten ${side}`;
    return 'hinten';
}

function describeDirection(item) {
    if (isPresent(item.relativeBearing)) {
        return describeRelativeDirection(item.relativeBearing);
    }
    if (isPresent(item.bearing)) {
        const index = Math.round(((item.bearing % 360) + 360) % 360 / 45) % 8;
        return `aus ${COMPASS_POINTS[index]}`;
    }
    return '';
}

function formatDistance(meters) {
    if (!isPresent(meters)) return '– m';
    if (meters >= 1000) return `${numberFormat.format(meters / 1000)} km`;
    return `${integerFormat.format(meters)} m`;
}

function formatSeconds(seconds) {
    return seconds < 10 ? numberFormat.format(seconds) : integerFormat.format(seconds);
}

function stationLabel(object) {
    if (object.lightBar || object.siren) return 'Einsatzfahrzeug';
    return STATION_TYPE_LABELS[object.type] ?? STATION_TYPE_LABELS.unknown;
}

function causeLabel(event) {
    if (event.cause && CAUSE_LABELS[event.cause]) return CAUSE_LABELS[event.cause];
    return 'Gefahr';
}

function isJam(event) {
    return JAM_CAUSES.includes(event?.cause);
}

function iconFor(object) {
    if (object.lightBar || object.siren) return 'emergency';
    return ICON_FOR_STATION_TYPE[object.type] ?? 'generic';
}

function isEmergency(object) {
    return Boolean(object.lightBar || object.siren);
}

/**
 * Nur bekannte Fahrtrichtungen/Zustände übernehmen – die Werte kommen aus dem Funkempfang
 */
function sanitizeSignals(trafficLight) {
    const signals = Array.isArray(trafficLight?.signals) ? trafficLight.signals : [];
    // Fußgängerfurt: genau ein Signal, dargestellt mit Fußgänger statt Richtungspfeil
    const crosswalk = trafficLight?.kind === 'crosswalk';
    return signals
        .filter((signal) => ['left', 'straight', 'right'].includes(signal?.maneuver))
        .slice(0, crosswalk ? 1 : MAX_SIGNALS)
        .map((signal) => ({
            maneuver: crosswalk ? 'crosswalk' : signal.maneuver,
            state: Object.hasOwn(SIGNAL_STATES, signal.state) ? signal.state : 'unavailable',
            remaining: Number.isFinite(signal.remaining) && signal.remaining >= 0 && signal.remaining <= MAX_REMAINING_SECONDS
                ? signal.remaining
                : null,
            minimum: signal.minimum === true,
            // Auf diesem Abbiegeweg haben Fußgänger gerade Grün
            pedestrians: !crosswalk && signal.pedestrians === true,
        }));
}

/**
 * Prognose für die Ankunft an der Haltlinie bei unveränderter Geschwindigkeit.
 * Nur wenn die Aussage sicher ist:
 *  - Grün endet vor der Ankunft (Restzeit exakt)            -> 'stop'
 *  - Grün hält mindestens bis zur Ankunft                   -> 'go'
 *  - Rot endet vor der Ankunft (Restzeit exakt)             -> 'go'
 *  - Rot hält mindestens bis zur Ankunft                    -> 'stop'
 *
 * @return {'go'|'stop'|null} null, wenn keine Restzeit kommt, das Rad (fast) steht oder nichts sicher ist
 */
function arrivalVerdict(signal, distance, speed) {
    if (!isPresent(signal.remaining) || !Number.isFinite(distance) || !Number.isFinite(speed)) return null;
    if (speed < MIN_SPEED_FOR_ARRIVAL_MPS) return null;
    const arrival = distance / speed;
    const endsBeforeArrival = signal.remaining < arrival;
    const isGreen = signal.state === 'green' || signal.state === 'green-permissive';
    const isRed = signal.state === 'red' || signal.state === 'red-amber';
    if (!isGreen && !isRed) return null;
    if (endsBeforeArrival) {
        // Ein "mindestens" sagt nichts darüber, wann der Zustand wirklich endet
        if (signal.minimum) return null;
        return isGreen ? 'stop' : 'go';
    }
    return isGreen ? 'go' : 'stop';
}

/**
 * Restzeit in ganzen Sekunden; "≥" wenn die Anlage nur das früheste Ende nennt
 */
function formatRemaining(signal) {
    if (!isPresent(signal.remaining)) return '';
    return `${signal.minimum ? '≥' : ''}${integerFormat.format(Math.ceil(signal.remaining))}`;
}

/**
 * Signalgeber mit Restzeit darunter (leer, wenn die Anlage keine sendet)
 */
function createSignalElement(signal) {
    const wrapper = document.createElement('span');
    wrapper.className = 'light-item';
    const time = document.createElement('span');
    time.className = 'light__time';
    // Prognose "bei Ankunft Grün/Rot" – nur wenn die Anlage Restzeiten sendet
    const verdict = document.createElement('span');
    verdict.className = 'light__verdict';
    wrapper.append(createSignalHead(signal), time, verdict);
    if (signal.pedestrians) {
        // Gelber Punkt mit Fußgänger an der Ecke des Signalgebers: beim Abbiegen queren Fußgänger bei Grün
        const badge = svgElement('svg', { class: 'light__pedestrians', viewBox: '0 0 24 24' });
        badge.append(
            svgElement('circle', { class: 'light__pedestrians-disc', cx: 12, cy: 12, r: 11 }),
            svgElement('path', { class: 'light__pedestrians-figure', d: MANEUVERS.crosswalk.arrow }),
        );
        wrapper.append(badge);
    }
    return wrapper;
}

/**
 * Signalgeber als SVG: oben der Richtungspfeil, darunter Gehäuse mit drei Lampen
 */
function createSignalHead(signal) {
    const state = SIGNAL_STATES[signal.state];
    const element = svgElement('svg', { class: 'light', viewBox: '0 0 24 70' });
    element.dataset.state = signal.state;
    if (state.blink) {
        element.dataset.blink = 'true';
    }
    element.append(
        svgElement('path', { class: 'light__arrow', d: MANEUVERS[signal.maneuver].arrow }),
        svgElement('rect', { class: 'light__housing', x: 3, y: 25, width: 18, height: 44, rx: 5 }),
    );
    for (const [lamp, positionY] of Object.entries(LAMP_POSITIONS)) {
        const circle = svgElement('circle', { class: `light__lamp light__lamp--${lamp}`, cx: 12, cy: positionY, r: 5 });
        if (state.lamps.includes(lamp)) {
            circle.dataset.lit = 'true';
        }
        element.append(circle);
    }
    /*
     * Bedingt verträgliches Grün heißt: fahren erlaubt, aber Vorrang beachten (z.B. Abbiegen mit
     * Gegenverkehr). Der gestrichelte Ring um die leuchtende Lampe sagt dasselbe wie die gestrichelte
     * Linie in der Kreuzungssicht. Das Gehäuse bleibt frei – gestrichelt heißt dort "unbekannt oder aus".
     */
    if (state.permissive) {
        element.append(svgElement('circle', { class: 'light__permissive', cx: 12, cy: LAMP_POSITIONS.green, r: 7 }));
    }
    return element;
}

function svgElement(name, attributes = {}) {
    const element = document.createElementNS(SVG_NAMESPACE, name);
    for (const [key, value] of Object.entries(attributes)) {
        element.setAttribute(key, String(value));
    }
    return element;
}

/**
 * Schnittpunkt eines Strahls aus der Mitte mit einem (eingerückten) Rechteck.
 * Peilung im Uhrzeigersinn ab "oben". Liefert Punkt und getroffene Seite.
 */
function edgePoint(bearingDeg, halfWidth, halfHeight) {
    const directionX = Math.sin(toRadians(bearingDeg));
    const directionY = -Math.cos(toRadians(bearingDeg));
    const scaleX = Math.abs(directionX) > 1e-6 ? halfWidth / Math.abs(directionX) : Infinity;
    const scaleY = Math.abs(directionY) > 1e-6 ? halfHeight / Math.abs(directionY) : Infinity;
    const scale = Math.min(scaleX, scaleY);
    const side = scaleX < scaleY
        ? (directionX < 0 ? 'left' : 'right')
        : (directionY < 0 ? 'top' : 'bottom');
    return { x: directionX * scale, y: directionY * scale, side };
}

const MAP_EXTENT = 4096;
// Kacheln im Speicher halten (eine Kachel ist bei Zoom 14 etwa 1,5 km breit)
const MAX_CACHED_TILES = 16;
const MAX_VISIBLE_TILES = 9;
// Obergrenze je Kachel – schützt vor kaputten Daten
const MAX_TILE_POINTS = 400000;
// Kurven-Pfeil: ab dieser Drehrate (°/s) für diese Dauer, bis sie so lange unter die untere Schwelle fällt.
// Dieselben Werte benutzt die App für das Blinker-Klicken (TurnDetector.kt).
const TURN_ON_DEG_PER_SEC = 8;
const TURN_OFF_DEG_PER_SEC = 4;
const TURN_CONFIRM_MS = 500;
const TURN_MIN_SPEED_MPS = 2;

/**
 * Erkennt aus der eigenen Drehrate, dass man gerade eine Kurve fährt. Das ist die gefahrene Kurve,
 * keine Absicht: Vor dem Einlenken weiß die Drehrate nichts.
 */
class TurnDetector {
    constructor() {
        this.turn = '';
        this.candidate = '';
        this.candidateSince = 0;
    }

    /**
     * @param {number|null} yawRate Drehrate in °/s, positiv = nach links
     * @param {number} speed m/s
     * @param {number} now Millisekunden
     * @returns {''|'left'|'right'}
     */
    update(yawRate, speed, now) {
        const usable = Number.isFinite(yawRate) && speed >= TURN_MIN_SPEED_MPS;
        const rate = usable ? yawRate : 0;
        const threshold = this.turn ? TURN_OFF_DEG_PER_SEC : TURN_ON_DEG_PER_SEC;
        let seen = '';
        if (rate >= threshold) seen = 'left';
        else if (rate <= -threshold) seen = 'right';
        // In die Gegenrichtung braucht es wieder die volle Schwelle
        if (this.turn && seen && seen !== this.turn && Math.abs(rate) < TURN_ON_DEG_PER_SEC) seen = '';
        if (seen !== this.candidate) {
            this.candidate = seen;
            this.candidateSince = now;
        }
        if (this.candidate !== this.turn && (!usable || now - this.candidateSince >= TURN_CONFIRM_MS)) {
            this.turn = this.candidate;
        }
        return this.turn;
    }
}

const ROAD_CLASSES = 4;

// Kennzeichen eines Linienzugs (Kartenformat 2); Bit 4–7 tragen die Ebene, die nur its-rx auswertet
const ROAD_ONEWAY_FORWARD = 1;
const ROAD_ONEWAY_REVERSE = 2;
const ROAD_BICYCLE_BOTH_WAYS = 4;
const SPEED_UNKNOWN = 0;
const SPEED_UNLIMITED = 255;

/*
 * Wie die eigene Geschwindigkeit zum Tempolimit steht. Gelb ab der Überschreitung, rot ab 5 km/h
 * darüber – Messfehler und das Vorauseilen des Tachos sollen nicht gleich alles rot färben.
 * Ohne bekanntes Limit bleibt es neutral; auf Wegen ohne Limit gibt es nichts zu überschreiten.
 */
const SPEED_RED_MARGIN_KMH = 5;

function speedLimitState(speedKmh, road) {
    if (!road || road.speed === SPEED_UNKNOWN || road.speed === SPEED_UNLIMITED) {
        return 'none';
    }
    if (speedKmh > road.speed + SPEED_RED_MARGIN_KMH) {
        return 'over';
    }
    return speedKmh > road.speed ? 'above' : 'none';
}
// Straße des Rads: höchstens so weit entfernt und höchstens so schräg zur Fahrtrichtung
const ROAD_MATCH_METERS = 25;
const ROAD_MATCH_ANGLE_DEG = 40;
// Falsche Fahrtrichtung nur melden, wenn man wirklich auf der Einbahnstraße ist
const WRONG_WAY_METERS = 10;
// So viel näher muss eine Fahrbahn in Gegenrichtung liegen, um einer in erlaubter Richtung vorgezogen zu werden
const WRONG_WAY_PENALTY_METERS = 15;
// Erst nach so vielen gleichen Lagebildern (5 pro Sekunde) umschalten – sonst flackert die Anzeige an Kreuzungen
const ROAD_STABLE_FRAMES = 4;

/**
 * Entpackte Kachel (Format siehe tools/roadmap/roadmap.py).
 *
 * @param {number} version Kartenformat: 1 = nur Geometrie, 2 = mit Kennzeichen und Tempolimit
 * @return {{paths: string[], lines: Array}} SVG-Pfad-Daten je Straßenklasse (Kacheleinheiten) und die
 *         Linienzüge für die Straßenerkennung: { kind, flags, speed, points: Int16Array [x0, y0, x1, y1, …] }
 */
function decodeMapTile(buffer, version) {
    const view = new DataView(buffer);
    const paths = Array.from({ length: ROAD_CLASSES }, () => []);
    const lines = [];
    const headerSize = version >= 2 ? 9 : 7;
    const lineCount = view.byteLength >= 2 ? view.getUint16(0, true) : 0;
    let offset = 2;
    let totalPoints = 0;
    for (let iFor1 = 0; iFor1 < lineCount; iFor1++) {
        if (offset + headerSize > view.byteLength) break;
        // Obere Bits des Klassen-Bytes: Radweg-Kennzeichen, die nur its-rx auswertet
        const kind = view.getUint8(offset) & 0x0f;
        const flags = version >= 2 ? view.getUint8(offset + 1) : 0;
        const speed = version >= 2 ? view.getUint8(offset + 2) : SPEED_UNKNOWN;
        const pointCount = view.getUint16(offset + headerSize - 6, true);
        let x = view.getUint16(offset + headerSize - 4, true);
        let y = view.getUint16(offset + headerSize - 2, true);
        offset += headerSize;
        if (pointCount < 2 || offset + (pointCount - 1) * 4 > view.byteLength) break;
        totalPoints += pointCount;
        if (totalPoints > MAX_TILE_POINTS) break;
        const points = new Int16Array(pointCount * 2);
        points[0] = x;
        points[1] = y;
        const parts = [`M${x} ${y}`];
        for (let iFor2 = 1; iFor2 < pointCount; iFor2++) {
            x += view.getInt16(offset, true);
            y += view.getInt16(offset + 2, true);
            offset += 4;
            points[iFor2 * 2] = x;
            points[iFor2 * 2 + 1] = y;
            parts.push(`L${x} ${y}`);
        }
        if (kind < ROAD_CLASSES) {
            paths[kind].push(parts.join(''));
            lines.push({ kind, flags, speed, points });
        }
    }
    return { paths: paths.map((list) => list.join('')), lines };
}

/**
 * Sucht in den Linienzügen einer Kachel die Straße, auf der das Rad fährt: der nächste Abschnitt,
 * der ungefähr in Fahrtrichtung verläuft. Rad- und Feldwege (Klasse 3) zählen nicht – gesucht ist
 * die Straße mit ihrem Tempolimit, auch wenn man auf dem Radweg daneben fährt.
 *
 * @param {Array}  lines   Linienzüge aus decodeMapTile
 * @param {number} pointX,pointY Position in Kacheleinheiten relativ zur Kachel
 * @param {number|null} heading Fahrtrichtung in Grad oder null
 * @param {number} metersPerUnit
 * @return {{distance, speed, flags, alongLine}|null} alongLine: true = Fahrt in Linienrichtung
 */
function matchRoad(lines, pointX, pointY, heading, metersPerUnit) {
    const reach = ROAD_MATCH_METERS / metersPerUnit;
    let best = null;
    let bestScore = Infinity;
    for (const line of lines) {
        if (line.kind > 2) continue;
        const points = line.points;
        for (let iFor1 = 0; iFor1 + 3 < points.length; iFor1 += 2) {
            const ax = points[iFor1];
            const ay = points[iFor1 + 1];
            const dx = points[iFor1 + 2] - ax;
            const dy = points[iFor1 + 3] - ay;
            // Grobe Vorprüfung über das umschließende Rechteck
            if (pointX < Math.min(ax, ax + dx) - reach || pointX > Math.max(ax, ax + dx) + reach
                || pointY < Math.min(ay, ay + dy) - reach || pointY > Math.max(ay, ay + dy) + reach) continue;
            const lengthSquared = dx * dx + dy * dy;
            if (lengthSquared === 0) continue;
            const t = clamp(((pointX - ax) * dx + (pointY - ay) * dy) / lengthSquared, 0, 1);
            const distance = Math.hypot(pointX - ax - t * dx, pointY - ay - t * dy) * metersPerUnit;
            if (distance > ROAD_MATCH_METERS) continue;

            // Kachel-y wächst nach Süden: Peilung des Abschnitts im Uhrzeigersinn ab Nord
            let alongLine = true;
            let angle = 0;
            if (heading !== null) {
                const bearing = Math.atan2(dx, -dy) * 180 / Math.PI;
                const difference = Math.abs(((heading - bearing + 540) % 360) - 180);
                alongLine = difference <= 90;
                angle = alongLine ? difference : 180 - difference;
                if (angle > ROAD_MATCH_ANGLE_DEG) continue;
            }
            /*
             * Nähe zählt, eine schräg verlaufende Straße ist aber unwahrscheinlicher. Straßen mit getrennten
             * Fahrbahnen sind zwei gegenläufige Einbahnstraßen wenige Meter nebeneinander: Dort gewinnt die
             * Fahrbahn in erlaubter Richtung, auch wenn die andere laut GNSS etwas näher liegt.
             */
            const againstOneway = Boolean(line.flags & (alongLine ? ROAD_ONEWAY_REVERSE : ROAD_ONEWAY_FORWARD));
            const score = distance + angle * 0.3 + (heading !== null && againstOneway ? WRONG_WAY_PENALTY_METERS : 0);
            if (score < bestScore) {
                bestScore = score;
                best = { distance, speed: line.speed, flags: line.flags, alongLine };
            }
        }
    }
    return best;
}

/*
 * Schrägansicht: Kamera hinter und über dem Rad, Abstände in Vielfachen der Sichtweite. Am Rad gilt derselbe
 * Maßstab wie in der Draufsicht, es steht bei egoFraction der Bildhöhe. Mit diesen Werten liegt der Horizont
 * oberhalb des Bilds, nach hinten bleibt knapp eine Sichtweite sichtbar, nach vorn gut fünf.
 */
const PERSPECTIVE = {
    pitchDeg: 60,
    heightRanges: 2.5,
    backRanges: 1.0,
    egoFraction: 0.70,
    // Gegenüber der Draufsicht so viel näher heran: Kamera und Maßstab gelten für Sichtweite / zoom
    zoom: 2.5,
    // Karte und Hilfslinien höchstens so weit voraus (Sichtweiten)
    maxAheadRanges: 6,
    // Näher an der Kamera wird nichts gezeichnet (Linien werden dort gekappt)
    nearMeters: 1.0,
};
// Hilfslinien der Schrägansicht; Beschriftungen mit weniger Abstand entfallen
const GRID_STEP_METERS = 20;
const GRID_LABEL_MIN_PIXELS = 16;
// Maße aus dem Funkempfang nur in diesem Rahmen übernehmen
const MAX_OBJECT_LENGTH_METERS = 60;
const MAX_OBJECT_WIDTH_METERS = 5;
// Höhe der Quader nach Fahrzeugart, Maße für Fahrzeuge ohne eigene Angabe (Länge, Breite)
const CUBOID_SHAPES = {
    car: { height: 1.5, length: 4.5, width: 1.8 },
    emergency: { height: 2.2, length: 5.5, width: 2.0 },
    truck: { height: 3.2, length: 8.0, width: 2.5 },
    bus: { height: 3.1, length: 12.0, width: 2.55 },
    tram: { height: 3.4, length: 30.0, width: 2.65 },
    motorcycle: { height: 1.4, length: 2.2, width: 0.8 },
    bicycle: { height: 1.6, length: 1.8, width: 0.6 },
    pedestrian: { height: 1.75, length: 0.5, width: 0.5 },
    generic: { height: 1.6, length: 4.0, width: 1.8 },
};

/**
 * Draufsicht: Meter im Bildsystem (x rechts, y unten = hinter dem Rad) linear auf Pixel, Rad in der Bildmitte
 */
class PlanProjection {
    constructor(width, height, pixelsPerMeter) {
        this.width = width;
        this.height = height;
        this.pixelsPerMeter = pixelsPerMeter;
        this.centerX = width / 2;
        this.centerY = height / 2;
        this.perspective = false;
    }

    /**
     * @return {{x: number, y: number, scale: number}} scale = Pixel je Meter an dieser Stelle
     */
    project(x, y) {
        return { x: this.centerX + x * this.pixelsPerMeter, y: this.centerY + y * this.pixelsPerMeter, scale: this.pixelsPerMeter };
    }

    /**
     * Linienzug in Metern als SVG-Pfad
     *
     * @param {Array<[number, number]>} points
     */
    pathData(points) {
        return points.map(([x, y], index) => {
            const point = this.project(x, y);
            return `${index === 0 ? 'M' : 'L'}${point.x.toFixed(1)} ${point.y.toFixed(1)}`;
        }).join('');
    }
}

/**
 * Schrägansicht: Lochkamera hinter und über dem Rad, geneigt nach vorn unten (siehe PERSPECTIVE)
 */
class PerspectiveProjection {
    /**
     * @param {number} rangeMeters    Sichtweite wie in der Draufsicht – bestimmt Kamerahöhe und -abstand
     * @param {number} pixelsPerMeter Maßstab der Draufsicht, gilt hier am Rad
     */
    constructor(width, height, rangeMeters, pixelsPerMeter) {
        this.width = width;
        this.height = height;
        this.perspective = true;
        this.pitch = toRadians(PERSPECTIVE.pitchDeg);
        this.cameraHeight = PERSPECTIVE.heightRanges * rangeMeters;
        this.cameraBack = PERSPECTIVE.backRanges * rangeMeters;
        this.cosine = Math.cos(this.pitch);
        this.sine = Math.sin(this.pitch);
        this.centerX = width / 2;
        const ego = this.toCamera(0, 0, 0);
        this.pixelsPerMeter = pixelsPerMeter;
        this.focal = pixelsPerMeter * ego.depth;
        this.axisY = PERSPECTIVE.egoFraction * height + this.focal * ego.up / ego.depth;
        /*
         * So weit reichen Karte und Hilfslinien: bis zum Bodenpunkt am oberen Bildrand. Dessen Sehstrahl hat
         * up/depth = axisY/focal; für einen Bodenpunkt gilt das bei forward = H (cos + k sin) / (sin - k cos).
         */
        const slope = this.axisY / this.focal;
        const denominator = this.sine - slope * this.cosine;
        const maximum = PERSPECTIVE.maxAheadRanges * rangeMeters;
        const forward = denominator > 1e-6 ? this.cameraHeight * (this.cosine + slope * this.sine) / denominator : Infinity;
        this.farMeters = Math.min(forward - this.cameraBack, maximum) * 1.05;
    }

    /**
     * Kamerakoordinaten: right nach rechts, depth entlang der Blickrichtung, up im Bild nach oben
     */
    toCamera(x, y, z) {
        const forward = -y + this.cameraBack;
        const lift = z - this.cameraHeight;
        return {
            right: x,
            depth: forward * this.cosine - lift * this.sine,
            up: forward * this.sine + lift * this.cosine,
        };
    }

    fromCamera(camera) {
        return {
            x: this.centerX + this.focal * camera.right / camera.depth,
            y: this.axisY - this.focal * camera.up / camera.depth,
            scale: this.focal / camera.depth,
        };
    }

    /**
     * @return {{x: number, y: number, scale: number}|null} null hinter der Nahebene
     */
    project(x, y, z = 0) {
        const camera = this.toCamera(x, y, z);
        return camera.depth >= PERSPECTIVE.nearMeters ? this.fromCamera(camera) : null;
    }

    /**
     * Linienzug in Metern als SVG-Pfad; was hinter der Nahebene liegt, wird abgeschnitten
     *
     * @param {Array<[number, number]>} points
     */
    pathData(points) {
        const near = PERSPECTIVE.nearMeters;
        const parts = [];
        let previous = null;
        let open = false;
        for (const [x, y] of points) {
            const camera = this.toCamera(x, y, 0);
            if (previous) {
                const previousVisible = previous.depth >= near;
                const visible = camera.depth >= near;
                if (previousVisible || visible) {
                    // Schnittpunkt mit der Nahebene, linear im Kamerasystem
                    const cut = (from, to) => {
                        const t = (near - from.depth) / (to.depth - from.depth);
                        return { right: from.right + (to.right - from.right) * t, depth: near, up: from.up + (to.up - from.up) * t };
                    };
                    const start = previousVisible ? previous : cut(previous, camera);
                    const end = visible ? camera : cut(previous, camera);
                    if (!open || !previousVisible) {
                        const point = this.fromCamera(start);
                        parts.push(`M${point.x.toFixed(1)} ${point.y.toFixed(1)}`);
                    }
                    const point = this.fromCamera(end);
                    parts.push(`L${point.x.toFixed(1)} ${point.y.toFixed(1)}`);
                    open = visible;
                } else {
                    open = false;
                }
            }
            previous = camera;
        }
        return parts.join('');
    }
}

/**
 * Straßen unter dem Lagebild. Jede Kachel ist eine SVG-Gruppe in Kacheleinheiten; pro Lagebild
 * ändert sich nur ihre Transformation (Position des Rads, Fahrtrichtung oben, Maßstab).
 */
class MapLayer {
    constructor(documentRoot) {
        this.group = documentRoot.getElementById('map');
        this.attribution = documentRoot.getElementById('map-attribution');
        // Schlüssel "x/y" -> { element: SVGGElement | null, lastUsed } ; element null = lädt oder fehlt
        this.tiles = new Map();
        this.revision = null;
        this.frame = 0;
        // Straße, auf der das Rad laut Karte fährt (siehe matchRoad), null = keine erkannt
        this.road = null;
    }

    clear() {
        this.group.replaceChildren();
        this.attribution.setAttribute('hidden', '');
        this.road = null;
    }

    /**
     * @param {object} ego         braucht lat/lon; heading optional (ohne: Norden oben)
     * @param {PlanProjection|PerspectiveProjection} projection Abbildung des Lagebilds
     * @param {number} width,height Größe der Szene in Pixeln
     */
    render(ego, projection, width, height) {
        const pixelsPerMeter = projection.pixelsPerMeter;
        const url = displaySettings.mapUrl;
        if (!url || !Number.isFinite(ego.lat) || !Number.isFinite(ego.lon)) {
            this.clear();
            return;
        }
        if (this.revision !== displaySettings.mapRevision) {
            // Karte wurde ersetzt oder gelöscht
            this.revision = displaySettings.mapRevision;
            this.tiles.clear();
            this.group.replaceChildren();
        }
        this.frame += 1;

        const zoom = displaySettings.mapZoom;
        const scale = (2 ** zoom) * MAP_EXTENT;
        const sinLatitude = Math.sin(toRadians(clamp(ego.lat, -85, 85)));
        const egoX = (ego.lon + 180) / 360 * scale;
        const egoY = (0.5 - Math.log((1 + sinLatitude) / (1 - sinLatitude)) / (4 * Math.PI)) * scale;
        const metersPerUnit = EARTH_CIRCUMFERENCE_METERS * Math.cos(toRadians(ego.lat)) / scale;
        const pixelsPerUnit = pixelsPerMeter * metersPerUnit;

        // Sichtbarer Umkreis: halbe Bilddiagonale (das Bild dreht sich mit der Fahrtrichtung) bzw. der Vorausblick
        const radiusUnits = projection.perspective
            ? projection.farMeters / metersPerUnit
            : Math.hypot(width, height) / 2 / pixelsPerUnit;
        const firstX = Math.floor((egoX - radiusUnits) / MAP_EXTENT);
        const lastX = Math.floor((egoX + radiusUnits) / MAP_EXTENT);
        const firstY = Math.floor((egoY - radiusUnits) / MAP_EXTENT);
        const lastY = Math.floor((egoY + radiusUnits) / MAP_EXTENT);
        if ((lastX - firstX + 1) * (lastY - firstY + 1) > MAX_VISIBLE_TILES) {
            // Maßstab zu klein für Straßen – nichts zeichnen statt alles zu laden
            this.clear();
            return;
        }

        const heading = Number.isFinite(ego.heading) ? ego.heading : 0;
        const visible = [];
        let road = null;
        for (let tileX = firstX; tileX <= lastX; tileX++) {
            for (let tileY = firstY; tileY <= lastY; tileY++) {
                const tile = this.requestTile(url, zoom, tileX, tileY);
                tile.lastUsed = this.frame;
                if (tile.element) {
                    if (projection.perspective) {
                        visible.push(MapLayer.projectTile(tile, tileX * MAP_EXTENT - egoX, tileY * MAP_EXTENT - egoY,
                            heading, metersPerUnit, projection));
                    } else {
                        tile.element.setAttribute('transform',
                            `translate(${(width / 2).toFixed(1)} ${(height / 2).toFixed(1)}) rotate(${(-heading).toFixed(1)}) `
                            + `scale(${pixelsPerUnit.toFixed(5)}) translate(${(tileX * MAP_EXTENT - egoX).toFixed(1)} ${(tileY * MAP_EXTENT - egoY).toFixed(1)})`);
                        visible.push(tile.element);
                    }
                    const candidate = matchRoad(tile.lines, egoX - tileX * MAP_EXTENT, egoY - tileY * MAP_EXTENT,
                        Number.isFinite(ego.heading) ? ego.heading : null, metersPerUnit);
                    if (candidate && (!road || candidate.distance < road.distance)) {
                        road = candidate;
                    }
                }
            }
        }
        this.group.replaceChildren(...visible);
        this.attribution.toggleAttribute('hidden', visible.length === 0);
        this.attribution.setAttribute('x', '8');
        this.attribution.setAttribute('y', String(height - 8));
        this.road = displaySettings.mapVersion >= 2 ? road : null;
        this.evict();
    }

    /**
     * Kachel für die Schrägansicht: jede Linie in Bildmeter umgerechnet und projiziert. Neu je Lagebild – eine
     * Transformation wie in der Draufsicht kann SVG für eine Perspektive nicht ausdrücken.
     *
     * @param {number} offsetX,offsetY Kachelursprung relativ zum Rad in Kacheleinheiten
     */
    static projectTile(tile, offsetX, offsetY, heading, metersPerUnit, projection) {
        const cosine = Math.cos(toRadians(heading));
        const sine = Math.sin(toRadians(heading));
        const far = projection.farMeters;
        const paths = Array.from({ length: ROAD_CLASSES }, () => []);
        for (const line of tile.lines) {
            const points = [];
            // Umschließendes Rechteck: Auch eine lange Gerade mit Enden weit draußen kann durchs Bild laufen
            let minX = Infinity;
            let maxX = -Infinity;
            let minY = Infinity;
            let maxY = -Infinity;
            for (let iFor1 = 0; iFor1 + 1 < line.points.length; iFor1 += 2) {
                const unitX = offsetX + line.points[iFor1];
                const unitY = offsetY + line.points[iFor1 + 1];
                // Wie rotate(-heading) in der Draufsicht: Fahrtrichtung oben
                const x = (unitX * cosine + unitY * sine) * metersPerUnit;
                const y = (unitY * cosine - unitX * sine) * metersPerUnit;
                minX = Math.min(minX, x);
                maxX = Math.max(maxX, x);
                minY = Math.min(minY, y);
                maxY = Math.max(maxY, y);
                points.push([x, y]);
            }
            if (maxX < -far || minX > far || maxY < -far || minY > far) continue;
            const data = projection.pathData(points);
            if (data) {
                paths[line.kind].push(data);
            }
        }
        const element = svgElement('g', { class: 'map__tile map__tile--perspective' });
        paths.forEach((list, kind) => {
            if (list.length > 0) {
                element.append(svgElement('path', { class: `map__road map__road--${kind}`, d: list.join('') }));
            }
        });
        return element;
    }

    requestTile(url, zoom, tileX, tileY) {
        const key = `${tileX}/${tileY}`;
        let tile = this.tiles.get(key);
        if (tile) return tile;
        tile = { element: null, lines: [], lastUsed: this.frame };
        this.tiles.set(key, tile);
        const revision = this.revision;
        fetch(`${url}/${zoom}/${tileX}/${tileY}`)
            .then((response) => (response.ok ? response.arrayBuffer() : null))
            .then((buffer) => {
                // Antwort einer inzwischen ersetzten Karte verwerfen
                if (!buffer || revision !== this.revision) return;
                const element = svgElement('g', { class: 'map__tile' });
                const decoded = decodeMapTile(buffer, displaySettings.mapVersion);
                decoded.paths.forEach((pathData, kind) => {
                    if (pathData) {
                        element.append(svgElement('path', { class: `map__road map__road--${kind}`, d: pathData }));
                    }
                });
                tile.lines = decoded.lines;
                tile.element = element;
            })
            .catch(() => {
                // Kachel fehlt oder ist beschädigt: ohne Straßen weiter
            });
        return tile;
    }

    evict() {
        if (this.tiles.size <= MAX_CACHED_TILES) return;
        const oldestFirst = [...this.tiles.entries()].sort((a, b) => a[1].lastUsed - b[1].lastUsed);
        for (const [key] of oldestFirst.slice(0, this.tiles.size - MAX_CACHED_TILES)) {
            this.tiles.delete(key);
        }
    }
}

/**
 * Kreuzungssicht: alle Zufahrts-Fahrstreifen und Fußgängerfurten der nächsten Ampelkreuzung in der Farbe ihres Signals.
 * Zufahrten als kurze Linie mit Querbalken an der Haltlinie (je Fahrtrichtung ein Abschnitt, von links nach rechts
 * aus Sicht des Ankommenden), Furten gestrichelt. Die eigene Zufahrt bzw. Furt ist hell umrandet.
 */
class JunctionLayer {
    constructor(documentRoot) {
        this.group = documentRoot.getElementById('junction');
    }

    clear() {
        this.group.replaceChildren();
    }

    /**
     * Prüft die Kreuzung und bringt sie in eine feste Form. Unbrauchbare Elemente fallen einzeln weg.
     *
     * @return {{lat: number, lon: number, elements: Array}|null}
     */
    static sanitize(junction) {
        if (!junction || !Number.isFinite(junction.lat) || !Number.isFinite(junction.lon) || !Array.isArray(junction.elements)) {
            return null;
        }
        const elements = [];
        for (const element of junction.elements.slice(0, MAX_JUNCTION_ELEMENTS)) {
            if (!JUNCTION_KINDS.includes(element?.kind) || !Array.isArray(element.points) || !Array.isArray(element.signals)) continue;
            const points = element.points.slice(0, MAX_JUNCTION_POINTS).filter((point) => Array.isArray(point)
                && Number.isFinite(point[0]) && Number.isFinite(point[1])
                && Math.abs(point[0]) <= MAX_JUNCTION_EXTENT_METERS && Math.abs(point[1]) <= MAX_JUNCTION_EXTENT_METERS);
            const states = element.signals.slice(0, MAX_SIGNALS)
                .map((signal) => (Object.hasOwn(JUNCTION_STATES, signal?.state ?? '') ? signal.state : 'unavailable'));
            if (points.length < 2 || states.length === 0) continue;
            elements.push({ kind: element.kind, points, states, own: element.own === true });
        }
        return elements.length > 0 ? { lat: junction.lat, lon: junction.lon, elements } : null;
    }

    /**
     * @param {object} ego            braucht lat/lon; heading optional (ohne: Norden oben)
     * @param {object|null} junction  Kreuzung aus dem Lagebild
     * @param {PlanProjection|PerspectiveProjection} projection Abbildung des Lagebilds
     * @param {number} width,height   Größe der Szene in Pixeln
     */
    render(ego, junction, projection, width, height) {
        const pixelsPerMeter = projection.pixelsPerMeter;
        const sanitized = displaySettings.showJunction && Number.isFinite(ego.lat) && Number.isFinite(ego.lon)
            ? JunctionLayer.sanitize(junction) : null;
        if (!sanitized) {
            this.clear();
            return;
        }
        // Referenzpunkt der Kreuzung relativ zum eigenen Standort, in Metern
        const referenceEast = (sanitized.lon - ego.lon) * METERS_PER_DEGREE_LATITUDE * Math.cos(toRadians(ego.lat));
        const referenceNorth = (sanitized.lat - ego.lat) * METERS_PER_DEGREE_LATITUDE;
        const visibleRadiusMeters = projection.perspective
            ? projection.farMeters
            : Math.hypot(width, height) / 2 / pixelsPerMeter;
        if (Math.hypot(referenceEast, referenceNorth) > visibleRadiusMeters + MAX_JUNCTION_EXTENT_METERS / 4) {
            this.clear();
            return;
        }
        // Ost/Nord ab der Kreuzung in Meter im Bildsystem (x rechts, y unten), Fahrtrichtung oben
        const heading = toRadians(Number.isFinite(ego.heading) ? ego.heading : 0);
        const cosine = Math.cos(heading);
        const sine = Math.sin(heading);
        const toImage = ([east, north]) => {
            const totalEast = referenceEast + east;
            const totalNorth = referenceNorth + north;
            return [totalEast * cosine - totalNorth * sine, -(totalEast * sine + totalNorth * cosine)];
        };

        // Umrandung der eigenen Elemente zuunterst, Furten unter den Zufahrten
        const outlines = [];
        const crosswalks = [];
        const lanes = [];
        for (const element of sanitized.elements) {
            const meters = element.points.map(toImage);
            const line = projection.pathData(meters);
            if (!line) continue;
            const decisive = element.states.reduce((worst, state) => (JUNCTION_STATES[state].rank > JUNCTION_STATES[worst].rank ? state : worst));
            if (element.own) {
                outlines.push(svgElement('path', { class: `junction__own junction__own--${element.kind}`, d: line }));
            }
            const path = svgElement('path', {
                class: `junction__line junction__line--${element.kind}`, d: line, 'data-color': JUNCTION_STATES[decisive].color,
            });
            if (JUNCTION_STATES[decisive].blink) {
                path.dataset.blink = '';
            }
            if (element.kind === 'crosswalk') {
                crosswalks.push(path);
                continue;
            }
            lanes.push(path, ...this.createStopBar(element, meters, projection));
        }
        // Die Linien sind schon in Bildpixeln
        this.group.removeAttribute('transform');
        this.group.replaceChildren(...outlines, ...crosswalks, ...lanes);
    }

    /**
     * Balken quer an der Haltlinie, je Signal ein Abschnitt. Die Signale stehen in der Reihenfolge
     * links – geradeaus – rechts, die Abschnitte liegen aus Sicht des Ankommenden genauso.
     */
    /**
     * @param {Array<[number, number]>} meters Punkte des Fahrstreifens in Metern im Bildsystem, Haltlinie zuerst
     */
    createStopBar(element, meters, projection) {
        const [stopX, stopY] = meters[0];
        // Fahrtrichtung: vom zweiten Punkt zur Haltlinie
        const travelX = stopX - meters[1][0];
        const travelY = stopY - meters[1][1];
        const length = Math.hypot(travelX, travelY);
        if (length < 1e-6) return [];
        // Links der Fahrtrichtung (Bildsystem: y nach unten)
        const leftX = travelY / length;
        const leftY = -travelX / length;
        // Mindestlänge in Pixeln, gemessen am Maßstab beim Rad
        const barLength = Math.max(JUNCTION_BAR_METERS[element.kind], JUNCTION_BAR_MIN_PIXELS / projection.pixelsPerMeter);
        const segmentLength = barLength / element.states.length;

        return element.states.map((state, index) => {
            const from = barLength / 2 - index * segmentLength;
            const to = from - segmentLength;
            const bar = svgElement('path', {
                class: 'junction__bar', 'data-color': JUNCTION_STATES[state].color,
                d: projection.pathData([[stopX + leftX * from, stopY + leftY * from], [stopX + leftX * to, stopY + leftY * to]]),
            });
            if (JUNCTION_STATES[state].blink) {
                bar.dataset.blink = '';
            }
            return bar;
        });
    }
}

/**
 * Lagebild: Rad in der Mitte (Fahrtrichtung oben), Warnungen als Symbol an der
 * Bildschirmkante, aus der sie kommen, zusätzlich als farbiger Kantenbalken.
 * Unkritische Fahrzeuge erscheinen klein und grau an ihrer wirklichen Position im Maßstab
 * (Sichtweite bis zum näheren Rand je nach Tempo oder Einstellung); was außerhalb liegt, als Sprechblase am Rand.
 * Mit importierter Karte liegen darunter die Straßen im selben Maßstab.
 *
 * Am Symbol: Geschwindigkeit in km/h mit Tendenzpfeil, "B"/"G" für Brems-/Gaspedal,
 * "R" für Rückwärtsfahrt, oranger Punkt für den Blinker (auf der Seite, auf der er im Bild
 * wirklich ist), Warndreieck für Warnblinker.
 */
class SceneRenderer {
    constructor(documentRoot) {
        // Sichtweite in Metern, null bis zum ersten Lagebild (siehe updateRange)
        this.rangeMeters = null;
        this.svg = documentRoot.getElementById('scene');
        this.ego = documentRoot.getElementById('ego');
        this.blockedOverlay = documentRoot.getElementById('blocked-overlay');
        this.blockedText = documentRoot.getElementById('blocked-reason');
        this.objects = documentRoot.getElementById('objects');
        this.edgeBars = documentRoot.getElementById('edge-bars');
        this.countdown = documentRoot.getElementById('countdown');
        this.northMarker = documentRoot.getElementById('north-marker');
        this.paths = documentRoot.getElementById('paths');
        this.focus = documentRoot.getElementById('focus');
        this.grid = documentRoot.getElementById('grid');
        this.cuboids = documentRoot.getElementById('cuboids');
        // Ende der Haltezeit des Declutter-Mode (performance.now()); 0 = aus
        this.declutterUntil = 0;
        this.map = new MapLayer(documentRoot);
        this.junction = new JunctionLayer(documentRoot);
    }

    /**
     * Versatz eines Objekts in Metern im Bildsystem (x rechts, y unten). Liegt das Bild in Fahrtrichtung,
     * ist der Versatz um den eigenen Kurs gedreht – genau wie die Symbole selbst platziert werden.
     *
     * @return {{x: number, y: number}|null} null, wenn Abstand oder Peilung fehlen
     */
    static objectOffset(object) {
        const hasRelative = isPresent(object.relativeBearing);
        const bearing = hasRelative ? object.relativeBearing : object.bearing;
        if (!isPresent(bearing) || !Number.isFinite(object.distance) || object.distance < 0) {
            return null;
        }
        const direction = toRadians(bearing);
        return { x: Math.sin(direction) * object.distance, y: -Math.cos(direction) * object.distance };
    }

    /**
     * Vorhergesagter Weg eines Objekts in Metern im Bildsystem. Die Punkte kommen als Versatz in Ost/Nord
     * ab der Position des Fahrzeugs; im Bild in Fahrtrichtung müssen sie um den eigenen Kurs gedreht werden.
     *
     * @return {Array<{x: number, y: number}>} leer, wenn es keinen Weg gibt oder das Objekt nicht platzierbar ist
     */
    static objectPath(object, ego) {
        const origin = SceneRenderer.objectOffset(object);
        if (!origin || !Array.isArray(object.path) || object.path.length < 2) {
            return [];
        }
        // Norden oben: nicht drehen. Fahrtrichtung oben: um den eigenen Kurs zurückdrehen.
        const turn = isPresent(object.relativeBearing) && isPresent(ego.heading) ? toRadians(ego.heading) : 0;
        const cosine = Math.cos(turn);
        const sine = Math.sin(turn);
        const points = [];
        for (const point of object.path) {
            if (!Array.isArray(point) || !Number.isFinite(point[0]) || !Number.isFinite(point[1])) continue;
            const [east, north] = point;
            points.push({
                x: origin.x + east * cosine - north * sine,
                y: origin.y - (north * cosine + east * sine),
            });
        }
        return points.length >= 2 ? points : [];
    }

    /**
     * @param {object} ego      Ego-Zustand aus der Nachricht
     * @param {Array}  warnings kritische Objekte, wichtigstes zuerst
     * @param {object|null} emergency Einsatzfahrzeug ohne Warnstufe (nur Info)
     * @param {Array}  others   unkritische Fahrzeuge, nächstes zuerst
     * @param {Array}  jams     Staumeldungen, nächste zuerst
     * @param {object|null} junction Kreuzungssicht, falls eine Ampelkreuzung in Reichweite ist
     */
    render(ego, warnings, emergency, others = [], jams = [], junction = null) {
        const bounds = this.svg.getBoundingClientRect();
        const width = Math.max(bounds.width, 1);
        const height = Math.max(bounds.height, 1);
        const base = Math.min(width, height);
        const centerX = width / 2;
        const centerY = height / 2;
        const iconSize = clamp(base * 0.28, 40, 120);
        const edgeBarWidth = clamp(base * 0.09, 12, 32);

        this.svg.setAttribute('viewBox', `0 0 ${width} ${height}`);
        this.svg.dataset.view = displaySettings.perspective ? 'perspective' : 'plan';
        this.ego.dataset.role = displaySettings.role;

        const shown = warnings.slice(0, MAX_WARNING_ICONS).map((object, index) => ({
            object,
            level: object.level,
            scale: index === 0 ? 1 : 0.65,
        }));
        // Einsatzfahrzeug nur ohne aktive Warnung ins Bild – sonst steht es nur in der Hinweiszeile
        if (emergency && shown.length === 0) {
            shown.push({ object: emergency, level: 'info', scale: 0.7 });
        }

        const objectNodes = [];
        const pathNodes = [];
        const focusNodes = [];
        const barNodes = [];
        // Je Seite ein Balken in der höchsten Stufe, die von dort kommt
        const barLevels = new Map();
        const occupiedSides = new Set();
        let usesAbsoluteBearing = false;

        // Aufgeräumt wird nur bei einer konkreten Warnung – mit Nachlauf, damit kurze Hinweise nicht flackern
        const warned = warnings.some((object) => object.level === 'caution' || object.level === 'danger');
        const timestamp = performance.now();
        if (warned) {
            this.declutterUntil = timestamp + DECLUTTER_HOLD_MS;
        }
        const declutter = timestamp < this.declutterUntil;
        this.svg.dataset.declutter = declutter ? 'on' : '';

        // Einheitlicher Maßstab für Karte und unkritische Fahrzeuge; die Symbole selbst behalten ihre Größe
        const infoSize = iconSize * 0.42;
        const infoMargin = infoSize * 0.56 + edgeBarWidth + 2;
        // Eingepasst wird auf die Fahrzeuge, die auch ein Symbol bekommen – nicht auf weiter entfernte dahinter
        const framed = declutter ? warnings.slice(0, MAX_WARNING_ICONS) : [];
        const range = this.updateRange(ego, framed);
        const projection = displaySettings.perspective
            ? new PerspectiveProjection(width, height, range / PERSPECTIVE.zoom, (base / 2 - infoMargin) * PERSPECTIVE.zoom / range)
            : new PlanProjection(width, height, (base / 2 - infoMargin) / range);
        const perspective = projection.perspective;
        // Das eigene Symbol steht in der Schrägansicht weiter unten und ist leicht gestaucht
        const egoPoint = projection.project(0, 0);
        const egoScale = base / 320;
        this.ego.setAttribute('transform', `translate(${egoPoint.x.toFixed(1)} ${egoPoint.y.toFixed(1)}) `
            + `scale(${egoScale.toFixed(3)} ${(egoScale * (perspective ? Math.cos(projection.pitch) * 1.2 : 1)).toFixed(3)})`);
        this.map.render(ego, projection, width, height);
        this.junction.render(ego, junction, projection, width, height);
        // Hilfslinien höchstens viermal so breit wie das Helm-Symbol (34 Einheiten breit)
        this.renderGrid(projection, height, 4 * 34 * egoScale);
        // Quader der Schrägansicht, am Ende von hinten nach vorn sortiert
        const cuboids = [];
        /*
         * Bildpunkt eines Versatzes in Metern, wenn er mit Abstand margin zum Rand im Bild liegt; sonst null.
         * In der Draufsicht entspricht das der bisherigen Prüfung gegen den halben Ausschnitt.
         */
        const placeInside = (offset, margin) => {
            const point = offset ? projection.project(offset.x, offset.y) : null;
            return point && point.x >= margin && point.x <= width - margin && point.y >= margin && point.y <= height - margin
                ? point : null;
        };
        // Symbole in der Schrägansicht nach Entfernung kleiner, über dem Quader
        const placeSymbol = (point, offset, object, size) => {
            if (!perspective) return { x: point.x, y: point.y, size };
            const shape = CUBOID_SHAPES[iconFor(object)] ?? CUBOID_SHAPES.generic;
            const scaled = size * clamp(point.scale / projection.pixelsPerMeter, 0.55, 1.1);
            const top = projection.project(offset.x, offset.y, shape.height) ?? point;
            return { x: top.x, y: top.y - scaled * 0.75, size: scaled };
        };

        /*
         * Staumeldungen zuunterst. its-rx kennt bisher nur den Ort des Ereignisses, nicht die Strecke:
         * im Bild eine Wellenlinie an dieser Stelle, außerhalb das Stau-Schild mit Entfernung am Rand.
         */
        for (const jam of jams.slice(0, MAX_JAM_MARKS)) {
            const hasRelative = isPresent(jam.relativeBearing);
            const bearing = hasRelative ? jam.relativeBearing : jam.bearing;
            if (!isPresent(bearing) || !Number.isFinite(jam.distance) || jam.distance < 0) continue;
            usesAbsoluteBearing ||= !hasRelative;

            const direction = toRadians(bearing);
            const jamPoint = placeInside({ x: Math.sin(direction) * jam.distance, y: -Math.cos(direction) * jam.distance }, infoMargin);
            if (jamPoint) {
                const jamSize = perspective ? infoSize * clamp(jamPoint.scale / projection.pixelsPerMeter, 0.55, 1.1) : infoSize;
                objectNodes.push(this.createJamNode(jamPoint.x, jamPoint.y, jamSize));
                continue;
            }
            const bubbleMargin = infoSize * 0.85 + edgeBarWidth + 2;
            const bubblePoint = edgePoint(bearing, width / 2 - bubbleMargin, height / 2 - bubbleMargin);
            objectNodes.push(this.createBubbleNode(
                '#icon-jam', 'bubble__sign', jam.distance, bearing, centerX + bubblePoint.x, centerY + bubblePoint.y, infoSize,
            ));
        }

        // Unkritische Fahrzeuge vor den Warnsymbolen, damit diese darüber liegen
        for (const object of others.slice(0, MAX_INFO_ICONS)) {
            const hasRelative = isPresent(object.relativeBearing);
            const bearing = hasRelative ? object.relativeBearing : object.bearing;
            if (!isPresent(bearing)) continue;
            usesAbsoluteBearing ||= !hasRelative;

            // Wirkliche Position im Maßstab; ohne Entfernung an den Rand
            const offset = SceneRenderer.objectOffset(object);
            const point = placeInside(offset, infoMargin);
            if (!point) {
                // Außerhalb des Bilds: Sprechblase am Rand, Spitze zeigt hinaus
                const bubbleMargin = infoSize * 0.85 + edgeBarWidth + 2;
                const bubblePoint = edgePoint(bearing, width / 2 - bubbleMargin, height / 2 - bubbleMargin);
                objectNodes.push(this.createBubbleNode(
                    `#icon-${iconFor(object)}`, 'bubble__icon', object.distance, bearing,
                    centerX + bubblePoint.x, centerY + bubblePoint.y, infoSize,
                ));
                continue;
            }
            // An der wirklichen Stelle, auch wenn das Symbol dabei das eigene in der Mitte überdeckt:
            // so bleibt erkennbar, auf welcher Straße das Fahrzeug fährt
            if (perspective) {
                cuboids.push(this.createCuboid(object, ego, offset, 'none', projection));
            }
            const symbol = placeSymbol(point, offset, object, infoSize);
            objectNodes.push(this.createObjectNode({ object, level: 'none' }, ego, symbol.x, symbol.y, symbol.size));
        }

        for (const entry of shown) {
            const { object } = entry;
            const hasRelative = isPresent(object.relativeBearing);
            const bearing = hasRelative ? object.relativeBearing : object.bearing;
            if (!isPresent(bearing)) continue;
            usesAbsoluteBearing ||= !hasRelative;

            const size = iconSize * entry.scale;
            const margin = size * 0.56 + edgeBarWidth + 2;
            const point = edgePoint(bearing, width / 2 - margin, height / 2 - margin);
            // Der Randbalken zeigt die Richtung auch dann, wenn das Symbol im Bild steht
            if (entry.level === 'danger' || (entry.level === 'caution' && !barLevels.has(point.side))) {
                barLevels.set(point.side, entry.level);
            }

            /*
             * Declutter-Mode: Das Fahrzeug steht an seiner wirklichen Stelle, nicht am Rand – nur so passen
             * Scheibe und vorhergesagter Weg zum Bild. Die Sichtweite ist dafür eingepasst; passt es trotzdem
             * nicht (Grenze der Sichtweite, fehlender Abstand), bleibt es am Rand wie sonst.
             */
            // Die Schrägansicht zeigt das Fahrzeug immer an seiner Stelle, sofern es im Bild liegt
            const offset = declutter || perspective ? SceneRenderer.objectOffset(object) : null;
            const inside = placeInside(offset, margin);
            if (!inside) {
                occupiedSides.add(point.side);
                objectNodes.push(this.createObjectNode(entry, ego, centerX + point.x, centerY + point.y, size));
                continue;
            }

            // Damit die Konfliktzeit nicht unter dem Fahrzeug landet
            occupiedSides.add(inside.y > egoPoint.y ? 'bottom' : 'top');
            const path = SceneRenderer.objectPath(object, ego);
            if (path.length >= 2) {
                pathNodes.push(this.createPredictedPath(path, entry.level, projection));
            }
            if (perspective) {
                // Statt der Scheibe ist der Quader selbst in der Farbe der Warnung
                cuboids.push(this.createCuboid(object, ego, offset, entry.level, projection));
            } else {
                focusNodes.push(svgElement('circle', {
                    class: 'prediction__disc',
                    'data-level': entry.level,
                    cx: inside.x.toFixed(1), cy: inside.y.toFixed(1), r: (size * DECLUTTER_DISC_SCALE / 2).toFixed(1),
                }));
            }
            const symbol = placeSymbol(inside, offset, object, size);
            objectNodes.push(this.createObjectNode(entry, ego, symbol.x, symbol.y, symbol.size));
        }
        for (const [side, level] of barLevels) {
            barNodes.push(this.createEdgeBar(side, level, width, height, edgeBarWidth));
        }

        const drawable = cuboids.filter(Boolean).sort((first, second) => second.depth - first.depth);
        this.cuboids.replaceChildren(...drawable.map((cuboid) => cuboid.node));
        this.objects.replaceChildren(...objectNodes);
        this.paths.replaceChildren(...pathNodes);
        this.focus.replaceChildren(...focusNodes);
        this.edgeBars.replaceChildren(...barNodes);

        this.northMarker.toggleAttribute('hidden', !usesAbsoluteBearing);
        this.northMarker.setAttribute('x', String(centerX));
        this.northMarker.setAttribute('y', String(edgeBarWidth + 20));

        this.renderCountdown(warnings[0], occupiedSides, centerX, egoPoint.y, base);
    }

    /**
     * Hilfslinien der Schrägansicht quer zur Fahrtrichtung alle GRID_STEP_METERS, rechts beschriftet.
     * In der Draufsicht leer.
     *
     * @param {number} maxLinePixels Länge einer Linie auf Höhe des Rads; weiter vorn perspektivisch kürzer,
     *        dahinter nicht länger
     */
    renderGrid(projection, height, maxLinePixels) {
        if (!projection.perspective) {
            this.grid.replaceChildren();
            return;
        }
        const nodes = [];
        let lastLabelY = Infinity;
        // Von hinten nach vorn: im Bild von unten nach oben
        const first = -Math.floor(projection.cameraBack / GRID_STEP_METERS) * GRID_STEP_METERS;
        for (let distance = first; distance <= projection.farMeters; distance += GRID_STEP_METERS) {
            if (distance === 0) continue;
            const anchor = projection.project(0, -distance);
            if (!anchor) continue;
            const halfMeters = maxLinePixels / 2 / Math.max(anchor.scale, projection.pixelsPerMeter);
            const data = projection.pathData([[-halfMeters, -distance], [halfMeters, -distance]]);
            if (!data) continue;
            nodes.push(svgElement('path', { class: 'grid__line', d: data }));
            if (anchor.y < GRID_LABEL_MIN_PIXELS || anchor.y > height - 4
                || lastLabelY - anchor.y < GRID_LABEL_MIN_PIXELS) continue;
            lastLabelY = anchor.y;
            // Rechts neben dem Linienende
            const end = projection.project(halfMeters, -distance) ?? anchor;
            const label = svgElement('text', {
                class: 'grid__label', x: (end.x + 4).toFixed(1), y: (anchor.y + 4).toFixed(1), 'text-anchor': 'start',
            });
            label.textContent = `${integerFormat.format(Math.abs(distance))} m`;
            nodes.push(label);
        }
        this.grid.replaceChildren(...nodes);
    }

    /**
     * Ausrichtung des Fahrzeugs im Bild in Grad (0 = nach oben), auch im Stand; null ohne Kurs
     */
    static bodyHeading(object, ego) {
        if (!Number.isFinite(object.heading)) return null;
        return isPresent(ego.heading) && isPresent(object.relativeBearing) ? object.heading - ego.heading : object.heading;
    }

    /**
     * Fahrzeug als Quader in der Schrägansicht: Grundfläche aus gemeldeter Länge und Breite (sonst typische Maße
     * der Fahrzeugart), Höhe nach Fahrzeugart. Gezeichnet werden nur die der Kamera zugewandten Flächen.
     *
     * @param {{x: number, y: number}} offset Mittelpunkt in Metern im Bildsystem
     * @return {{node: SVGGElement, depth: number}|null} null, wenn er die Nahebene schneidet
     */
    createCuboid(object, ego, offset, level, projection) {
        const shape = CUBOID_SHAPES[iconFor(object)] ?? CUBOID_SHAPES.generic;
        const measured = (value, maximum) => (Number.isFinite(value) && value > 0 && value <= maximum ? value : null);
        const halfLength = (measured(object.length, MAX_OBJECT_LENGTH_METERS) ?? shape.length) / 2;
        const halfWidth = (measured(object.width, MAX_OBJECT_WIDTH_METERS) ?? shape.width) / 2;
        const angle = toRadians(SceneRenderer.bodyHeading(object, ego) ?? 0);
        // Längs- und Querachse im Bildsystem (y nach unten)
        const forwardX = Math.sin(angle);
        const forwardY = -Math.cos(angle);
        const rightX = Math.cos(angle);
        const rightY = Math.sin(angle);
        // Grundfläche reihum: vorn links, vorn rechts, hinten rechts, hinten links
        const ground = [[1, -1], [1, 1], [-1, 1], [-1, -1]].map(([along, across]) => [
            offset.x + forwardX * along * halfLength + rightX * across * halfWidth,
            offset.y + forwardY * along * halfLength + rightY * across * halfWidth,
        ]);
        const bottom = ground.map(([x, y]) => projection.project(x, y, 0));
        const top = ground.map(([x, y]) => projection.project(x, y, shape.height));
        if ([...bottom, ...top].some((point) => !point)) return null;

        // Kamera im Bildsystem: hinter dem Rad (y positiv) und darüber
        const cameraY = projection.cameraBack;
        const faces = [];
        for (let iFor1 = 0; iFor1 < 4; iFor1++) {
            const next = (iFor1 + 1) % 4;
            const middleX = (ground[iFor1][0] + ground[next][0]) / 2;
            const middleY = (ground[iFor1][1] + ground[next][1]) / 2;
            // Außen ist vom Mittelpunkt weg; sichtbar, wenn die Kamera auf dieser Seite steht
            const facing = (middleX - offset.x) * (0 - middleX) + (middleY - offset.y) * (cameraY - middleY);
            if (facing <= 0) continue;
            faces.push({
                distance: Math.hypot(middleX, cameraY - middleY),
                points: [bottom[iFor1], bottom[next], top[next], top[iFor1]],
            });
        }
        faces.sort((first, second) => second.distance - first.distance);
        const polygon = (points, className) => svgElement('polygon', {
            class: className, points: points.map((point) => `${point.x.toFixed(1)},${point.y.toFixed(1)}`).join(' '),
        });
        const node = svgElement('g', { class: 'cuboid', 'data-level': level });
        node.append(...faces.map((face) => polygon(face.points, 'cuboid__side')), polygon(top, 'cuboid__top'));
        return { node, depth: projection.toCamera(offset.x, offset.y, 0).depth };
    }

    /**
     * Sichtweite bis zum näheren Bildrand in Metern, weich nachgeführt
     *
     * @param {Array} framed Objekte, die samt ihrem vorhergesagten Weg ins Bild passen müssen (Declutter-Mode).
     *        Leer: Sichtweite wie eingestellt bzw. nach Geschwindigkeit.
     */
    updateRange(ego, framed = []) {
        let target = MAP_RANGES[displaySettings.mapRange];
        if (target === undefined) {
            const speed = ego.fix && Number.isFinite(ego.speed) ? ego.speed : 0;
            target = clamp(speed * AUTO_RANGE_LOOKAHEAD_SECONDS, MAP_RANGES.near, MAP_RANGES.far);
        }
        /*
         * Declutter-Mode: so nah heran wie möglich, aber das warnende Fahrzeug und sein Weg bleiben im Bild.
         * Maßgeblich ist der weiteste Punkt auf der engeren Bildachse, denn so ist die Sichtweite definiert.
         */
        if (framed.length > 0) {
            let required = 0;
            for (const object of framed) {
                const offset = SceneRenderer.objectOffset(object);
                if (!offset) continue;
                required = Math.max(required, Math.abs(offset.x), Math.abs(offset.y));
                for (const point of SceneRenderer.objectPath(object, ego)) {
                    required = Math.max(required, Math.abs(point.x), Math.abs(point.y));
                }
            }
            if (required > 0) {
                target = clamp(required * DECLUTTER_RANGE_MARGIN, MAP_RANGES.near, MAP_RANGES.far);
            }
        }
        this.rangeMeters = this.rangeMeters === null ? target : this.rangeMeters + (target - this.rangeMeters) * RANGE_SMOOTHING;
        // Nah am Ziel einrasten, sonst ändert sich der Maßstab endlos um Bruchteile
        if (Math.abs(this.rangeMeters - target) < 0.5) {
            this.rangeMeters = target;
        }
        return this.rangeMeters;
    }

    /**
     * Vorhergesagter Weg eines warnenden Fahrzeugs als gepunktete Linie
     *
     * @param {Array} path Punkte in Metern im Bildsystem (siehe objectPath)
     */
    createPredictedPath(path, level, projection) {
        const data = projection.pathData(path.map((point) => [point.x, point.y]));
        return svgElement('path', { class: 'prediction__path', 'data-level': level, d: data });
    }

    createObjectNode(entry, ego, x, y, size) {
        const { object } = entry;
        const group = svgElement('g', { class: 'object', 'data-level': entry.level, transform: `translate(${x.toFixed(1)} ${y.toFixed(1)})` });

        const plateSize = size * 1.12;
        group.append(svgElement('rect', {
            class: 'object__plate',
            x: -plateSize / 2, y: -plateSize / 2, width: plateSize, height: plateSize, rx: plateSize * 0.18,
        }));

        // Relative Fahrtrichtung des Objekts (ohne Ego-Kurs absolut, Nord oben)
        let relativeHeading = null;
        if (isPresent(object.heading) && (object.speed ?? 0) >= MIN_SPEED_FOR_HEADING_MPS) {
            relativeHeading = isPresent(ego.heading) && isPresent(object.relativeBearing)
                ? object.heading - ego.heading
                : object.heading;
        }

        // Seitenansicht-Icons schauen nach rechts – bei Fahrt nach links spiegeln
        const facesLeft = isPresent(relativeHeading) && Math.sin(toRadians(relativeHeading)) < -0.1;
        // Symbol etwas kleiner und nach oben gerückt: darunter steht die Geschwindigkeit, darüber Pedal/Rückwärts
        const iconDrawSize = size * 0.7;
        const icon = svgElement('use', {
            href: `#icon-${iconFor(object)}`, class: 'object__icon',
            x: -iconDrawSize / 2, y: -iconDrawSize / 2 - plateSize * 0.05, width: iconDrawSize, height: iconDrawSize,
        });
        if (facesLeft) {
            icon.setAttribute('transform', 'scale(-1 1)');
        }
        group.append(icon);

        if (isPresent(relativeHeading)) {
            const start = plateSize * 0.54;
            const tip = plateSize * 0.74;
            const head = plateSize * 0.1;
            const arrow = svgElement('g', { class: 'object__heading', transform: `rotate(${relativeHeading.toFixed(1)})` });
            arrow.append(
                svgElement('line', { x1: 0, y1: -start, x2: 0, y2: -tip + head }),
                svgElement('path', { d: `M0 ${-tip} L${head} ${-tip + head * 1.4} L${-head} ${-tip + head * 1.4} Z` }),
            );
            group.append(arrow);
        }

        // Für die Blinker zählt die Ausrichtung des Fahrzeugs im Bild auch im Stand (wartender Abbieger)
        const bodyHeading = SceneRenderer.bodyHeading(object, ego);
        this.appendVehicleSignals(group, object, plateSize, bodyHeading);
        if (object.wideOncoming === true) {
            group.append(SceneRenderer.createWideMarker(plateSize, bodyHeading ?? 0));
        }
        return group;
    }

    /**
     * "<-[Fahrzeug]->" quer zur Fahrtrichtung: Dieses Fahrzeug ist breit und kommt in der Einbahnstraße entgegen
     */
    static createWideMarker(plateSize, bodyHeading) {
        const inner = plateSize * 0.62;
        const outer = plateSize * 0.9;
        const head = plateSize * 0.1;
        const marker = svgElement('g', { class: 'object__wide', transform: `rotate(${bodyHeading.toFixed(1)})` });
        for (const side of [-1, 1]) {
            marker.append(
                svgElement('line', { x1: side * inner, y1: 0, x2: side * (outer - head), y2: 0 }),
                svgElement('path', { d: `M${side * outer} 0 L${side * (outer - head * 1.4)} ${head} L${side * (outer - head * 1.4)} ${-head} Z` }),
            );
        }
        return marker;
    }

    /**
     * Sprechblase für ein weit entferntes Fahrzeug: Symbol und Entfernung, die Spitze
     * zeigt in die Richtung, in der es außerhalb des Bilds liegt.
     */
    /**
     * Stau an der gemeldeten Stelle: halbtransparente gelbe Wellenlinie
     */
    createJamNode(x, y, size) {
        const group = svgElement('g', { class: 'jam', transform: `translate(${x.toFixed(1)} ${y.toFixed(1)})` });
        const waveLength = size * 0.5;
        const amplitude = size * 0.22;
        const waves = 4;
        let path = `M${(-waveLength * waves / 2).toFixed(1)} 0`;
        for (let iFor1 = 0; iFor1 < waves; iFor1 += 1) {
            const sign = iFor1 % 2 === 0 ? -1 : 1;
            path += ` q${(waveLength / 2).toFixed(1)} ${(sign * amplitude * 2).toFixed(1)} ${waveLength.toFixed(1)} 0`;
        }
        group.append(svgElement('path', { class: 'jam__wave', d: path, 'stroke-width': (size * 0.2).toFixed(1) }));
        return group;
    }

    /**
     * Sprechblase am Bildrand für etwas außerhalb des Ausschnitts: Symbol, darunter die Entfernung
     *
     * @param {string} iconHref  Verweis auf das Symbol (#icon-…)
     * @param {string} iconClass bubble__icon für Strichzeichnungen, bubble__sign für fertige Schilder
     */
    createBubbleNode(iconHref, iconClass, distance, bearing, x, y, size) {
        const group = svgElement('g', { class: 'bubble', transform: `translate(${x.toFixed(1)} ${y.toFixed(1)})` });
        const bubbleWidth = size * 1.5;
        const bubbleHeight = size * 1.25;

        // Spitze zuerst, damit der Rahmen der Blase darüber liegt. Sie ragt in jeder Richtung
        // gleich weit über den Rand der Blase hinaus.
        const direction = toRadians(bearing);
        const reach = Math.min(
            bubbleWidth / 2 / Math.max(Math.abs(Math.sin(direction)), 1e-6),
            bubbleHeight / 2 / Math.max(Math.abs(Math.cos(direction)), 1e-6),
        ) + size * 0.4;
        const tip = svgElement('path', {
            class: 'bubble__tip',
            d: `M${(-size * 0.22).toFixed(1)} 0 L0 ${(-reach).toFixed(1)} L${(size * 0.22).toFixed(1)} 0 Z`,
            transform: `rotate(${bearing.toFixed(1)})`,
        });
        group.append(tip, svgElement('rect', {
            class: 'bubble__body',
            x: -bubbleWidth / 2, y: -bubbleHeight / 2, width: bubbleWidth, height: bubbleHeight, rx: size * 0.3,
        }));

        const iconSize = size * 0.75;
        group.append(svgElement('use', {
            href: iconHref, class: iconClass,
            x: -iconSize / 2, y: -bubbleHeight / 2 + size * 0.02, width: iconSize, height: iconSize,
        }));
        const label = svgElement('text', {
            class: 'bubble__text', x: 0, y: bubbleHeight / 2 - size * 0.14, 'font-size': (size * 0.32).toFixed(1), 'text-anchor': 'middle',
        });
        label.textContent = formatDistance(distance);
        group.append(label);
        return group;
    }

    /**
     * Zusatzinfos aus der CAM rund um die Plakette. Alle Werte kommen aus dem Funkempfang:
     * nur echte Booleans und endliche Zahlen werden übernommen.
     *
     * @param {number|null} bodyHeading Ausrichtung des Fahrzeugs im Bild (0 = nach oben), null wenn unbekannt
     */
    appendVehicleSignals(group, object, plateSize, bodyHeading) {
        const half = plateSize / 2;

        // Unterer Streifen der Plakette: Geschwindigkeit in km/h mit Tendenz
        if (Number.isFinite(object.speed) && object.speed >= 0) {
            let trend = '';
            if (Number.isFinite(object.acceleration)) {
                if (object.acceleration >= TREND_THRESHOLD_MPS2) trend = '↑';
                else if (object.acceleration <= -TREND_THRESHOLD_MPS2) trend = '↓';
            }
            const speed = svgElement('text', {
                class: 'object__speed', x: 0, y: plateSize * 0.4, 'font-size': (plateSize * 0.26).toFixed(1), 'text-anchor': 'middle',
            });
            speed.textContent = `${integerFormat.format(object.speed * 3.6)}${trend}`;
            group.append(speed);
        }

        // Obere Ecken: Pedal links (Bremse hat Vorrang), Rückwärtsfahrt rechts
        const badgeAttributes = { y: -plateSize * 0.25, 'font-size': (plateSize * 0.22).toFixed(1) };
        const pedal = object.brake === true ? 'B' : object.gas === true ? 'G' : '';
        if (pedal) {
            const badge = svgElement('text', {
                class: 'object__badge', 'data-kind': pedal === 'B' ? 'brake' : 'gas',
                x: -plateSize * 0.42, 'text-anchor': 'start', ...badgeAttributes,
            });
            badge.textContent = pedal;
            group.append(badge);
        }
        if (object.reversing === true) {
            const badge = svgElement('text', {
                class: 'object__badge', 'data-kind': 'reverse', x: plateSize * 0.42, 'text-anchor': 'end', ...badgeAttributes,
            });
            badge.textContent = 'R';
            group.append(badge);
        }

        const left = object.indicatorLeft === true;
        const right = object.indicatorRight === true;
        if (left && right) {
            // Beide Blinker zugleich = Warnblinker: Dreieck oben in der Mitte
            const triangleSize = plateSize * 0.24;
            group.append(svgElement('use', {
                href: '#icon-hazard', class: 'object__hazard',
                x: -triangleSize / 2, y: -plateSize * 0.47, width: triangleSize, height: triangleSize,
            }));
        } else if (left || right) {
            /*
             * Punkt auf dem Rand der Plakette, und zwar auf der Seite, auf der der Blinker im Bild wirklich ist:
             * Kommt das Fahrzeug entgegen, liegt seine linke Seite im Bild rechts; quert es von links nach
             * rechts, liegt sie oben. Ohne bekannte Ausrichtung bleibt es bei links/rechts im Bild.
             */
            const sideAngle = toRadians((bodyHeading ?? 0) + (left ? -90 : 90));
            const directionX = Math.sin(sideAngle);
            const directionY = -Math.cos(sideAngle);
            const toBorder = half / Math.max(Math.abs(directionX), Math.abs(directionY));
            group.append(svgElement('circle', {
                class: 'object__indicator',
                cx: (directionX * toBorder).toFixed(1), cy: (directionY * toBorder).toFixed(1), r: plateSize * 0.11,
            }));
        }
    }

    createEdgeBar(side, level, width, height, barWidth) {
        const geometry = {
            left: { x: 0, y: 0, width: barWidth, height },
            right: { x: width - barWidth, y: 0, width: barWidth, height },
            top: { x: 0, y: 0, width, height: barWidth },
            bottom: { x: 0, y: height - barWidth, width, height: barWidth },
        }[side];
        return svgElement('rect', { class: 'edge-bar', 'data-level': level, ...geometry });
    }

    renderCountdown(primary, occupiedSides, centerX, centerY, base) {
        if (!primary || !isPresent(primary.timeToConflict)) {
            this.countdown.setAttribute('hidden', '');
            return;
        }
        // Unter das Rad, außer dort sitzt schon ein Symbol – dann darüber
        const fontSize = base * 0.15;
        const offset = base * 0.14 + fontSize;
        const placeAbove = occupiedSides.has('bottom') && !occupiedSides.has('top');
        const y = placeAbove ? centerY - offset + fontSize * 0.35 : centerY + offset;
        this.countdown.textContent = `${formatSeconds(primary.timeToConflict)} s`;
        this.countdown.setAttribute('x', String(centerX));
        this.countdown.setAttribute('y', y.toFixed(1));
        this.countdown.setAttribute('font-size', fontSize.toFixed(1));
        this.countdown.removeAttribute('hidden');
    }

    /**
     * Warndreieck mit dem Grund über der Karte, und das eigene Symbol tritt ab.
     *
     * Das Overlay liegt über dem Lagebild statt darin: Dessen Koordinatensystem bekommt seinen
     * Maßstab erst beim Zeichnen, und ohne Position wird gar nicht gezeichnet – ausgerechnet dann
     * soll der Hinweis aber stehen.
     *
     * @param {string|null} reason null = alles in Ordnung, dann gilt wieder das Verkehrsmittel
     */
    showBlocked(reason) {
        const blocked = Boolean(reason);
        this.ego.toggleAttribute('hidden', blocked);
        this.blockedOverlay.toggleAttribute('hidden', !blocked);
        if (blocked) {
            this.blockedText.textContent = reason;
        }
    }

    clear() {
        this.objects.replaceChildren();
        this.paths.replaceChildren();
        this.focus.replaceChildren();
        this.grid.replaceChildren();
        this.cuboids.replaceChildren();
        this.edgeBars.replaceChildren();
        this.countdown.setAttribute('hidden', '');
        this.northMarker.setAttribute('hidden', '');
        this.declutterUntil = 0;
        this.svg.dataset.declutter = '';
        this.map.clear();
        this.junction.clear();
    }
}

/**
 * Kurzer Warnton über WebAudio (im Kiosk mit --autoplay-policy=no-user-gesture-required)
 */
class AlertSound {
    constructor(enabled) {
        this.enabled = enabled;
        this.context = null;
    }

    beep(frequency, repetitions) {
        if (!this.enabled) return;
        try {
            this.context ??= new AudioContext();
            const startTime = this.context.currentTime;
            for (let iFor1 = 0; iFor1 < repetitions; iFor1++) {
                const oscillator = this.context.createOscillator();
                const gain = this.context.createGain();
                oscillator.frequency.value = frequency;
                gain.gain.value = 0.3;
                oscillator.connect(gain).connect(this.context.destination);
                const beginAt = startTime + iFor1 * 0.18;
                oscillator.start(beginAt);
                oscillator.stop(beginAt + 0.12);
            }
        } catch {
            // Kein Audio verfügbar – optisch reicht
        }
    }
}

class SituationView {
    constructor(documentRoot) {
        this.body = documentRoot.body;
        this.scene = new SceneRenderer(documentRoot);
        this.warningText = documentRoot.getElementById('warning-text');
        this.infoEmergency = documentRoot.getElementById('info-emergency');
        this.infoEmergencyText = documentRoot.getElementById('info-emergency-text');
        this.infoHazard = documentRoot.getElementById('info-hazard');
        this.infoHazardText = documentRoot.getElementById('info-hazard-text');
        this.infoLight = documentRoot.getElementById('info-light');
        this.infoLightSignals = documentRoot.getElementById('info-light-signals');
        this.infoLightDistance = documentRoot.getElementById('info-light-distance');
        this.infoLightDescription = documentRoot.getElementById('info-light-description');
        this.lastSignalKey = '';
        this.infoRoad = documentRoot.getElementById('info-road');
        this.infoSpeed = documentRoot.getElementById('info-speed');
        this.infoSpeedText = documentRoot.getElementById('info-speed-text');
        this.infoWrongWay = documentRoot.getElementById('info-wrong-way');
        this.infoCycleTrack = documentRoot.getElementById('info-cycle-track');
        this.infoEgoSpeed = documentRoot.getElementById('info-ego-speed');
        this.infoEgoSpeedValue = documentRoot.getElementById('info-ego-speed-value');
        this.turnDetector = new TurnDetector();
        this.simulationBanner = documentRoot.getElementById('simulation-banner');
        this.simulationName = '';
        this.infoRoadDescription = documentRoot.getElementById('info-road-description');
        this.shownRoadKey = '';
        this.pendingRoadKey = '';
        this.pendingRoadFrames = 0;
        this.eventList = documentRoot.getElementById('event-list');
        this.viewToggle = documentRoot.getElementById('view-toggle');
        displaySettings.perspective = SituationView.loadPerspective();
        this.viewToggle.setAttribute('aria-pressed', String(displaySettings.perspective));
        this.viewToggle.addEventListener('click', () => {
            displaySettings.perspective = !displaySettings.perspective;
            this.viewToggle.setAttribute('aria-pressed', String(displaySettings.perspective));
            SituationView.storePerspective(displaySettings.perspective);
            this.rerender();
        });
        this.objectList = documentRoot.getElementById('object-list');
        this.statusConnection = documentRoot.getElementById('status-connection');
        this.statusGnss = documentRoot.getElementById('status-gnss');
        this.statusStats = documentRoot.getElementById('status-stats');
        this.statusHeading = documentRoot.getElementById('status-heading');
        this.statusHeadingText = documentRoot.getElementById('status-heading-text');
        this.compassNeedle = documentRoot.getElementById('compass-needle');
        this.lastWarningText = '';
        // Grund, warum gerade nichts empfangen wird; null = alles läuft
        this.blockedReason = null;
        this.lastSituation = null;
    }

    /**
     * @param {boolean} active Ein Szenario läuft
     * @param {string} [name] Name des Szenarios, falls bekannt (sonst bleibt der zuletzt genannte)
     */
    setSimulation(active, name) {
        if (typeof name === 'string' && name !== '') {
            this.simulationName = name;
        }
        if (!active) {
            this.simulationName = '';
        }
        this.simulationBanner.hidden = !active;
        this.simulationBanner.textContent = this.simulationName ? `Simulation: ${this.simulationName}` : 'Simulation';
    }

    setConnection(online) {
        this.statusConnection.dataset.state = online ? 'online' : 'offline';
        this.statusConnection.textContent = online ? 'verbunden' : 'offline';
        if (!online) {
            this.lastSituation = null;
            this.body.dataset.level = 'unknown';
            this.scene.clear();
            this.infoEmergency.hidden = true;
            this.infoHazard.hidden = true;
            this.statusHeading.hidden = true;
            this.infoRoad.hidden = true;
            this.infoEgoSpeed.hidden = true;
            this.shownRoadKey = '';
            this.renderTrafficLight(null);
            this.setWarningText('Keine Verbindung zum Empfänger');
            // Sonst bliebe das Warndreieck mit einem Grund stehen, der nicht mehr gilt
            this.blockedReason = null;
            this.scene.showBlocked(null);
        }
    }

    /**
     * Warum gerade nichts empfangen wird – oder null, wenn alles läuft.
     *
     * Die Karte bleibt dabei stehen, solange eine Position bekannt ist: Sie kommt vom Smartphone und
     * hat mit dem Empfänger nichts zu tun. An die Stelle des eigenen Symbols tritt ein Warndreieck
     * mit dem Grund darunter, damit niemand ein leeres Bild für "nichts in der Nähe" hält.
     */
    setBlocked(reason) {
        if (reason === this.blockedReason) {
            return;
        }
        this.blockedReason = reason;
        this.scene.showBlocked(reason);
        if (reason) {
            // Ohne Empfang gibt es keine Fahrzeuge und keine Ampeln mehr zu zeigen
            this.body.dataset.level = 'unknown';
            this.infoEmergency.hidden = true;
            this.infoHazard.hidden = true;
            this.renderTrafficLight(null);
            this.setWarningText(reason);
        }
    }

    setWarningText(text) {
        // aria-live nur bei echter Änderung neu befüllen, sonst plappert der Screenreader
        if (text !== this.lastWarningText) {
            this.warningText.textContent = text;
            this.lastWarningText = text;
        }
    }

    /**
     * Gespeicherte Ansicht; ohne nutzbaren Speicher (WebView ohne DOM-Storage, privater Modus) die Draufsicht
     */
    static loadPerspective() {
        try {
            return localStorage.getItem(SituationView.PERSPECTIVE_KEY) === '1';
        } catch {
            return false;
        }
    }

    static storePerspective(enabled) {
        try {
            localStorage.setItem(SituationView.PERSPECTIVE_KEY, enabled ? '1' : '0');
        } catch {
            // Dann gilt die Wahl nur bis zum Neuladen
        }
    }

    rerender() {
        if (this.lastSituation) {
            this.render(this.lastSituation);
        }
    }

    render(situation) {
        this.lastSituation = situation;
        const ego = situation.ego ?? {};
        const objects = Array.isArray(situation.objects) ? situation.objects : [];
        const events = Array.isArray(situation.events) ? situation.events : [];

        this.renderStatus(ego, situation.stats ?? {});

        const knownLevel = ['none', 'caution', 'danger'].includes(situation.level) ? situation.level : 'unknown';
        this.body.dataset.level = ego.fix ? knownLevel : 'unknown';

        if (!ego.fix) {
            this.scene.clear();
            this.setWarningText('Kein GNSS-Fix, keine Kollisionsbewertung');
        } else {
            // Server sortiert nach Warnstufe, dann Distanz
            const warnings = objects.filter((object) => object.level === 'danger' || object.level === 'caution');
            const emergency = objects.find((object) => isEmergency(object) && !warnings.includes(object)) ?? null;
            // Rest nach Entfernung (Server sortiert so); das Einsatzfahrzeug hat ggf. sein eigenes Symbol
            // Breite Fahrzeuge, die in der Einbahnstraße entgegenkommen, zeigt das Bild auch ohne die übrigen Fahrzeuge
            const others = objects.filter((object) => !warnings.includes(object) && !(object === emergency && warnings.length === 0)
                && (displaySettings.showOthers || object.wideOncoming === true));
            this.scene.render(ego, warnings, emergency, others, events.filter(isJam), situation.junction ?? null);
            this.setWarningText(this.describeWarning(warnings[0]));
        }

        this.renderInfobar(objects, events);
        this.renderTrafficLight(ego.fix ? situation.trafficLight : null, ego.speed);
        this.renderRoad(ego.fix ? this.scene.map.road : null, ego);
        // Stellt its-rx fest: Dann warnt Parallelverkehr auf der Fahrbahn nebenan nicht
        this.infoCycleTrack.hidden = !(ego.fix && ego.cycleTrack === true);
        this.infoEgoSpeed.hidden = !ego.fix;
        const egoKmh = (Number.isFinite(ego.speed) ? ego.speed : 0) * 3.6;
        this.infoEgoSpeedValue.textContent = integerFormat.format(egoKmh);
        this.infoEgoSpeed.dataset.limit = speedLimitState(egoKmh, ego.fix ? this.scene.map.road : null);
        this.scene.ego.dataset.turn = ego.fix ? this.turnDetector.update(ego.yawRate ?? null, ego.speed ?? 0, performance.now()) : '';
        this.renderLists(objects, events);
    }

    /**
     * Unten rechts: Tempolimit der Straße laut Karte (grau mit Fragezeichen, wenn die Karte keines kennt)
     * und ein Verbotsschild, wenn man in eine Einbahnstraße gegen die Fahrtrichtung fährt.
     */
    renderRoad(road, ego) {
        // Kurz stabil halten: an Kreuzungen springt die nächste Straße sonst hin und her
        const key = road ? `${road.speed}/${this.onewayState(road, ego)}` : '';
        if (key === this.pendingRoadKey) {
            this.pendingRoadFrames += 1;
        } else {
            this.pendingRoadKey = key;
            this.pendingRoadFrames = 1;
        }
        if (key !== this.shownRoadKey && this.pendingRoadFrames < ROAD_STABLE_FRAMES) return;
        if (key === this.shownRoadKey) return;
        this.shownRoadKey = key;

        this.infoRoad.hidden = !road;
        if (!road) return;
        const oneway = this.onewayState(road, ego);
        const wrongWay = oneway === 'against';
        // SVG-Elemente kennen die Eigenschaft "hidden" nicht – nur das Attribut wirkt
        this.infoWrongWay.toggleAttribute('hidden', !wrongWay);

        let kind = 'known';
        let text = String(road.speed);
        let description = `Tempolimit ${road.speed}`;
        if (road.speed === SPEED_UNKNOWN) {
            kind = 'unknown';
            text = '?';
            description = 'Tempolimit unbekannt';
        } else if (road.speed === SPEED_UNLIMITED) {
            kind = 'unlimited';
            text = '–';
            description = 'kein Tempolimit';
        }
        this.infoSpeed.dataset.kind = kind;
        this.infoSpeedText.textContent = text;
        // Nur die falsche Richtung wird gezeigt. Ein Schild für "Einbahnstraße in Fahrtrichtung" verwirrte:
        // In der Karte sind auch Kreisverkehre und getrennte Fahrbahnen Einbahnstraßen.
        this.infoRoadDescription.textContent = wrongWay ? `${description}. Einbahnstraße, falsche Richtung` : description;
    }

    /**
     * Einbahnstraße laut Karte, bezogen auf die eigene Fahrtrichtung.
     *
     * Gilt auch im Stand: its-rx meldet dann den letzten gültigen Kurs, wie bei der Ampelzuordnung.
     * Nach dem Wenden im Stand stimmt die Angabe erst wieder, wenn man losfährt.
     *
     * @return {''|'along'|'against'|'exempt'} exempt: gegen die Einbahn, als Radfahrer aber erlaubt
     */
    onewayState(road, ego) {
        if (displaySettings.role === 'pedestrian' || road.distance > WRONG_WAY_METERS) return '';
        if (!(road.flags & (ROAD_ONEWAY_FORWARD | ROAD_ONEWAY_REVERSE)) || !Number.isFinite(ego.heading)) return '';
        const against = road.alongLine ? Boolean(road.flags & ROAD_ONEWAY_REVERSE) : Boolean(road.flags & ROAD_ONEWAY_FORWARD);
        if (!against) return 'along';
        return displaySettings.role === 'cyclist' && (road.flags & ROAD_BICYCLE_BOTH_WAYS) ? 'exempt' : 'against';
    }

    renderTrafficLight(trafficLight, egoSpeed = null) {
        const signals = sanitizeSignals(trafficLight);
        this.infoLight.hidden = signals.length === 0;
        if (signals.length === 0) {
            this.lastSignalKey = '';
            return;
        }

        const distance = Number.isFinite(trafficLight.distance) ? trafficLight.distance : null;
        this.infoLightDistance.textContent = formatDistance(distance);

        // Signalgeber nur bei geändertem Signalbild neu aufbauen (Lagebild kommt 5x pro Sekunde)
        const signalKey = signals.map((signal) => `${signal.maneuver}=${signal.state}${signal.pedestrians ? '+p' : ''}`).join(',');
        if (signalKey !== this.lastSignalKey) {
            this.lastSignalKey = signalKey;
            this.infoLightSignals.replaceChildren(...signals.map(createSignalElement));
            const description = signals
                .map((signal) => `${MANEUVERS[signal.maneuver].label} ${SIGNAL_STATES[signal.state].label}`
                    + (signal.pedestrians ? ', Fußgänger queren' : ''))
                .join(', ');
            this.infoLightDescription.textContent = `Ampel voraus: ${description}`;
        }

        // Restzeiten und Ankunftsprognose laufen mit jedem Lagebild weiter
        const timeElements = this.infoLightSignals.querySelectorAll('.light__time');
        const verdictElements = this.infoLightSignals.querySelectorAll('.light__verdict');
        signals.forEach((signal, index) => {
            timeElements[index].textContent = formatRemaining(signal);
            const verdict = arrivalVerdict(signal, distance, egoSpeed);
            verdictElements[index].dataset.verdict = verdict ?? '';
            verdictElements[index].textContent = verdict === 'go' ? '✓' : verdict === 'stop' ? '✗' : '';
            verdictElements[index].title = verdict === 'go' ? 'bei Ankunft Grün' : verdict === 'stop' ? 'bei Ankunft Rot' : '';
        });
    }

    describeWarning(primary) {
        if (!primary) return 'Frei';
        if (primary.yielding) {
            // Das Fahrzeug bremst für das Rad: Hinweis statt Warnung
            return `Aufmerksamkeit: ${stationLabel(primary)} ${describeDirection(primary)} bremst`;
        }
        const prefix = primary.level === 'danger' ? 'Achtung' : 'Vorsicht';
        const timing = isPresent(primary.timeToConflict) ? `, ${formatSeconds(primary.timeToConflict)} Sekunden` : '';
        return `${prefix}: ${stationLabel(primary)} ${describeDirection(primary)}${timing}`;
    }

    renderStatus(ego, stats) {
        this.statusGnss.dataset.state = ego.fix ? 'online' : 'offline';
        this.statusGnss.textContent = ego.fix ? `GNSS · ${integerFormat.format((ego.speed ?? 0) * 3.6)} km/h` : 'kein GNSS';
        // Das Lagebild zeigt die Fahrtrichtung nach oben – Norden liegt um den Kurs gegen den Uhrzeigersinn gedreht
        const hasHeading = Boolean(ego.fix) && Number.isFinite(ego.heading);
        this.statusHeading.hidden = !hasHeading;
        if (hasHeading) {
            const heading = ((ego.heading % 360) + 360) % 360;
            this.compassNeedle.setAttribute('transform', `rotate(${(-heading).toFixed(1)})`);
            this.statusHeadingText.textContent = `${integerFormat.format(heading)}°`;
        }
        this.statusStats.textContent =
            `RX ${stats.frames ?? 0} · CAM ${stats.cam ?? 0} · DENM ${stats.denm ?? 0} · SPAT ${stats.spatem ?? 0}`;
    }

    renderInfobar(objects, events) {
        const emergency = objects.find(isEmergency);
        if (emergency) {
            this.infoEmergencyText.textContent = `${formatDistance(emergency.distance)} ${describeDirection(emergency)}`;
        }
        this.infoEmergency.hidden = !emergency;

        // Staumeldungen stehen im Lagebild, nicht hier
        const nearestEvent = events.find((event) => !isJam(event));
        if (nearestEvent) {
            this.infoHazardText.textContent = `${causeLabel(nearestEvent)} ${formatDistance(nearestEvent.distance)}`;
        }
        this.infoHazard.hidden = !nearestEvent;
    }

    renderLists(objects, events) {
        this.fillList(this.eventList, events.slice(0, MAX_LIST_ENTRIES).map((event) => ({
            label: causeLabel(event),
            value: `${formatDistance(event.distance)} ${describeDirection(event)}`,
            level: 'none',
        })), 'Keine Meldungen');

        this.fillList(this.objectList, objects.slice(0, MAX_LIST_ENTRIES).map((object) => ({
            label: stationLabel(object),
            value: `${formatDistance(object.distance)} ${describeDirection(object)}`,
            level: object.level,
        })), 'Kein Verkehr');
    }

    fillList(listElement, entries, emptyText) {
        const items = entries.map((entry) => {
            const item = document.createElement('li');
            item.dataset.level = entry.level;
            const label = document.createElement('span');
            label.textContent = entry.label;
            const value = document.createElement('span');
            value.textContent = entry.value;
            item.append(label, value);
            return item;
        });
        if (items.length === 0) {
            const item = document.createElement('li');
            item.className = 'list__empty';
            item.textContent = emptyText;
            items.push(item);
        }
        listElement.replaceChildren(...items);
    }
}

class SituationClient {
    constructor(view, sound) {
        this.view = view;
        this.sound = sound;
        this.reconnectDelay = RECONNECT_MIN_MS;
        this.lastLevel = 'none';
        this.staleTimer = null;
        this.socket = null;
        this.bridge = false;
    }

    connect() {
        const scheme = location.protocol === 'https:' ? 'wss' : 'ws';
        this.socket = new WebSocket(`${scheme}://${location.host}/ws`);
        this.socket.addEventListener('open', () => {
            this.reconnectDelay = RECONNECT_MIN_MS;
            this.view.setConnection(true);
            this.armStaleTimer();
        });
        this.socket.addEventListener('message', (event) => this.handleMessage(event.data));
        this.socket.addEventListener('close', () => this.scheduleReconnect());
        this.socket.addEventListener('error', () => this.socket.close());
    }

    scheduleReconnect() {
        clearTimeout(this.staleTimer);
        this.view.setConnection(false);
        this.lastLevel = 'none';
        setTimeout(() => this.connect(), this.reconnectDelay);
        this.reconnectDelay = Math.min(this.reconnectDelay * 2, RECONNECT_MAX_MS);
    }

    armStaleTimer() {
        clearTimeout(this.staleTimer);
        this.staleTimer = setTimeout(() => this.onStale(), STALE_TIMEOUT_MS);
    }

    onStale() {
        if (this.bridge) {
            this.view.setConnection(false);
        } else {
            this.socket?.close();
        }
    }

    /**
     * Rolle an its-rx schicken (bestimmt dort die Ampelauswahl). Ohne Verbindung passiert nichts –
     * nach dem Verbinden meldet its-rx seine Rolle, die Anzeige übernimmt sie.
     */
    sendRole(role) {
        if (this.socket?.readyState === WebSocket.OPEN && ROLES.includes(role)) {
            this.socket.send(JSON.stringify({ type: 'config', role }));
        }
    }

    /**
     * Szenario des Simulators am Pi starten ('start' mit id) oder anhalten ('stop')
     */
    sendSimulation(action, id = null) {
        if (this.socket?.readyState === WebSocket.OPEN) {
            this.socket.send(JSON.stringify(id === null ? { type: 'simulation', action } : { type: 'simulation', action, id }));
        }
    }

    /**
     * Kopplungsverwaltung am Pi: 'open' öffnet das Kopplungsfenster, 'forget' entfernt alle gekoppelten Geräte.
     * its-rx nimmt das nur von lokalen Verbindungen an.
     */
    sendPairing(action) {
        if (this.socket?.readyState === WebSocket.OPEN) {
            this.socket.send(JSON.stringify({ type: 'pairing', action }));
        }
    }

    /**
     * Android-App: Daten kommen per evaluateJavascript statt über den WebSocket
     */
    startBridge() {
        this.bridge = true;
        this.view.setConnection(false);
        window.itsBridge = {
            receive: (json) => {
                this.view.setConnection(true);
                this.handleMessage(json);
            },
            configure: (settings) => {
                applyDisplaySettings(settings);
                this.view.rerender();
            },
            setConnection: (online) => {
                this.view.setConnection(Boolean(online));
                if (online) {
                    this.armStaleTimer();
                } else {
                    clearTimeout(this.staleTimer);
                }
            },
            /**
             * Warum gerade nichts empfangen wird (Text) oder null, wenn alles läuft. Die App weiß das
             * aus dem Zustand des Empfängers – im Browser am Pi gibt es diesen Aufruf nicht.
             */
            setBlocked: (reason) => {
                this.view.setBlocked(typeof reason === 'string' && reason.length > 0 ? reason : null);
            },
        };
    }

    handleMessage(data) {
        let message;
        try {
            message = JSON.parse(data);
        } catch {
            return;
        }
        // Im Browser kommt die Rolle aus dem Status von its-rx, in der App aus den Einstellungen
        if ((message?.type === 'hello' || message?.type === 'status') && !this.bridge) {
            applyDisplaySettings({ role: message.role });
            this.view.rerender();
        }
        if (message?.type === 'pairing') {
            this.onPairing?.(message);
        }
        if (message?.type === 'simulation') {
            this.onSimulation?.(message);
            this.view.setSimulation(message.state === 'starting' || message.state === 'running', message.name);
        }
        // Browser: its-rx meldet die Simulation im Status. App: Sie steckt im Lagebild (aus dem Status per BLE).
        if ((message?.type === 'hello' || message?.type === 'status' || message?.type === 'situation')
            && typeof message.simulation === 'boolean') {
            this.view.setSimulation(message.simulation);
        }
        if (message?.type !== 'situation') return;

        this.armStaleTimer();
        this.view.render(message);

        // Ton nur beim Hochstufen
        if (message.level === 'danger' && this.lastLevel !== 'danger') {
            this.sound.beep(1760, 3);
        } else if (message.level === 'caution' && this.lastLevel === 'none') {
            this.sound.beep(880, 1);
        }
        this.lastLevel = message.level;
    }
}

/**
 * Einstellungsmenü für den Browser am Pi (Touchscreen). Rolle geht an its-rx, der Rest wirkt nur in der Anzeige
 * und wird im Browser gemerkt, soweit der das zulässt.
 */
class SettingsDialog {
    constructor(documentRoot, view, client) {
        this.view = view;
        this.client = client;
        this.dialog = documentRoot.getElementById('settings-dialog');
        this.form = this.dialog.querySelector('form');
        this.button = documentRoot.getElementById('settings-button');

        this.restore();
        this.button.hidden = false;
        this.button.addEventListener('click', () => {
            this.fill();
            this.dialog.showModal();
            this.renderPairing();
        });
        this.form.addEventListener('change', () => this.apply());

        this.pairing = documentRoot.getElementById('pairing');
        this.pairingStatus = documentRoot.getElementById('pairing-status');
        this.pairingForget = documentRoot.getElementById('pairing-forget');
        this.pairingState = null;
        this.pairingOpenUntil = 0;
        this.forgetArmedTimer = null;
        client.onPairing = (state) => this.updatePairing(state);
        documentRoot.getElementById('pairing-open').addEventListener('click', () => client.sendPairing('open'));
        this.pairingForget.addEventListener('click', () => this.forgetPairings());
        setInterval(() => this.renderPairing(), 1000);

        this.simulation = documentRoot.getElementById('simulation');
        this.simulationStatus = documentRoot.getElementById('simulation-status');
        this.simulationSelect = documentRoot.getElementById('simulation-select');
        this.simulationStart = documentRoot.getElementById('simulation-start');
        this.simulationStop = documentRoot.getElementById('simulation-stop');
        this.simulationList = '';
        client.onSimulation = (state) => this.updateSimulation(state);
        this.simulationStart.addEventListener('click', () => {
            if (this.simulationSelect.value) {
                client.sendSimulation('start', this.simulationSelect.value);
            }
        });
        this.simulationStop.addEventListener('click', () => client.sendSimulation('stop'));
    }

    /**
     * Liste und Zustand der Szenarien von its-rx. Namen kommen aus Dateien auf dem Pi und werden
     * nur als Text eingesetzt.
     */
    updateSimulation(state) {
        const scenarios = Array.isArray(state.scenarios)
            ? state.scenarios.filter((scenario) => typeof scenario?.id === 'string' && typeof scenario?.name === 'string').slice(0, 64)
            : [];
        this.simulation.hidden = scenarios.length === 0;

        // Liste nur neu aufbauen, wenn sie sich geändert hat – sonst spränge die Auswahl beim Bedienen zurück
        const listKey = JSON.stringify(scenarios);
        if (listKey !== this.simulationList) {
            this.simulationList = listKey;
            const selected = this.simulationSelect.value;
            this.simulationSelect.replaceChildren(...scenarios.map((scenario) => {
                const option = document.createElement('option');
                option.value = scenario.id;
                option.textContent = scenario.name;
                return option;
            }));
            if (scenarios.some((scenario) => scenario.id === selected)) {
                this.simulationSelect.value = selected;
            }
        }

        const active = state.state === 'starting' || state.state === 'running';
        const name = typeof state.name === 'string' ? state.name : '';
        const message = typeof state.message === 'string' ? state.message : '';
        const texts = {
            starting: `Wird vorbereitet: ${name}`,
            running: `Läuft: ${name}`,
            error: `Fehler: ${message || 'Szenario konnte nicht gestartet werden'}`,
        };
        this.simulationStatus.textContent = texts[state.state] ?? 'Kein Szenario aktiv';
        this.simulationStatus.dataset.open = String(state.state === 'running');
        this.simulationStatus.dataset.error = String(state.state === 'error');
        if (active && scenarios.some((scenario) => scenario.id === state.id)) {
            this.simulationSelect.value = state.id;
        }
        this.simulationStart.disabled = active;
        this.simulationStop.disabled = !active && state.state !== 'error';
    }

    updatePairing(state) {
        this.pairingState = {
            bonded: Number.isInteger(state.bonded) ? state.bonded : 0,
            connected: Number.isInteger(state.connected) ? state.connected : 0,
        };
        const openSeconds = Number.isFinite(state.openSeconds) ? Math.max(0, state.openSeconds) : 0;
        this.pairingOpenUntil = openSeconds > 0 ? Date.now() + openSeconds * 1000 : 0;
        this.pairing.hidden = false;
        this.renderPairing();
    }

    renderPairing() {
        if (!this.pairingState || !this.dialog.open) return;

        const { bonded, connected } = this.pairingState;
        const parts = [];
        if (bonded === 0) {
            parts.push('Kein Gerät gekoppelt');
        } else {
            parts.push(`${bonded} ${bonded === 1 ? 'Gerät' : 'Geräte'} gekoppelt, ${connected > 0 ? 'verbunden' : 'nicht verbunden'}`);
        }
        const secondsLeft = Math.ceil((this.pairingOpenUntil - Date.now()) / 1000);
        if (secondsLeft > 0) {
            const seconds = String(secondsLeft % 60).padStart(2, '0');
            parts.push(`Kopplung möglich: noch ${Math.floor(secondsLeft / 60)}:${seconds}`);
        } else {
            parts.push('Kopplung gesperrt');
        }
        this.pairingStatus.textContent = parts.join(' · ');
        this.pairingStatus.dataset.open = String(secondsLeft > 0);
        this.pairingForget.disabled = bonded === 0;
    }

    /**
     * Löschen braucht zwei Tipper: Der erste schärft den Knopf für ein paar Sekunden
     */
    forgetPairings() {
        if (this.forgetArmedTimer === null) {
            this.pairingForget.textContent = 'Wirklich löschen?';
            this.pairingForget.dataset.armed = 'true';
            this.forgetArmedTimer = setTimeout(() => this.disarmForget(), 4000);
            return;
        }
        this.disarmForget();
        this.client.sendPairing('forget');
    }

    disarmForget() {
        clearTimeout(this.forgetArmedTimer);
        this.forgetArmedTimer = null;
        this.pairingForget.textContent = 'Kopplungen löschen';
        delete this.pairingForget.dataset.armed;
    }

    fill() {
        this.form.elements.role.value = displaySettings.role;
        this.form.elements.directionStyle.value = displaySettings.directionStyle;
        this.form.elements.showOthers.checked = displaySettings.showOthers;
        this.form.elements.showJunction.checked = displaySettings.showJunction;
        this.form.elements.mapRange.value = displaySettings.mapRange;
    }

    apply() {
        const role = this.form.elements.role.value;
        if (role !== displaySettings.role) {
            this.client.sendRole(role);
        }
        applyDisplaySettings({
            role,
            directionStyle: this.form.elements.directionStyle.value,
            showOthers: this.form.elements.showOthers.checked,
            showJunction: this.form.elements.showJunction.checked,
            mapRange: this.form.elements.mapRange.value,
        });
        try {
            localStorage.setItem(SettingsDialog.STORAGE_KEY, JSON.stringify({
                directionStyle: displaySettings.directionStyle, showOthers: displaySettings.showOthers,
                mapRange: displaySettings.mapRange, showJunction: displaySettings.showJunction,
            }));
        } catch {
            // Kein Speicher (z.B. Inkognito im Kiosk): gilt dann bis zum Neustart des Browsers
        }
        this.view.rerender();
    }

    restore() {
        try {
            applyDisplaySettings(JSON.parse(localStorage.getItem(SettingsDialog.STORAGE_KEY) ?? '{}'));
        } catch {
            // Nichts gemerkt oder unlesbar
        }
    }
}
SettingsDialog.STORAGE_KEY = 'its-display-settings';
SituationView.PERSPECTIVE_KEY = 'its-view-perspective';

const parameters = new URLSearchParams(location.search);
const bridgeMode = parameters.has('bridge');
// In der App übernimmt Android Ton und Sprache
const soundEnabled = !bridgeMode && parameters.get('sound') !== '0';
applyDisplaySettings({
    directionStyle: parameters.get('directions') ?? undefined,
    showOthers: parameters.has('others') ? parameters.get('others') !== '0' : undefined,
});
const view = new SituationView(document);
const client = new SituationClient(view, new AlertSound(soundEnabled));
window.addEventListener('resize', () => view.rerender());
if (bridgeMode) {
    // Die App zeigt Verbindung und Positionsquelle in ihrer Kopfleiste
    document.body.dataset.bridge = '';
    client.startBridge();
} else {
    // URL-Parameter (oben) haben Vorrang vor gemerkten Einstellungen
    const urlSettings = { ...displaySettings };
    new SettingsDialog(document, view, client);
    applyDisplaySettings({
        directionStyle: parameters.has('directions') ? urlSettings.directionStyle : undefined,
        showOthers: parameters.has('others') ? urlSettings.showOthers : undefined,
    });
    client.connect();
}
