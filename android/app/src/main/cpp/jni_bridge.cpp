// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * JNI-Brücke der nativen Bibliothek (docs/plan-esp32.md, Stufe 5): ReceiverEngine für den ESP32 am USB,
 * dazu der Selbsttest der Debug-Seite. Gegenstück ist engine/NativeEngine.kt.
 */

#include "dot11_frame.hpp"
#include "its_receiver.hpp"
#include "message_decoder.hpp"
#include "receiver_engine.hpp"
// Testdaten der gtest-Suite (anonymisierte Mitschnitte) für den Selbsttest
#include "cam_messages.hpp"
#include "hex.hpp"
#include "traffic_light_messages.hpp"
#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/common/position_provider.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <jni.h>
#include <pthread.h>
#include <algorithm>
#include <cstdint>
#include <exception>
#include <format>
#include <memory>
#include <span>
#include <string>

namespace
{

using namespace citsbike;

JavaVM* javaVm = nullptr;
// Ein Thread, den die Engine angehängt hat, löst sich beim Beenden wieder (sonst bricht die JVM ab)
pthread_key_t detachKey;

/**
 * JNIEnv des aktuellen Threads; hängt den Thread der Engine beim ersten Rückruf an die JVM
 */
JNIEnv* attachedEnv()
{
    JNIEnv* env = nullptr;
    if (javaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) {
        return env;
    }
    if (javaVm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
        return nullptr;
    }
    pthread_setspecific(detachKey, env);
    return env;
}

/**
 * Eine Engine samt dem Kotlin-Objekt, das ihre Nachrichten bekommt
 */
struct EngineHandle
{
    jobject receiver = nullptr;
    jmethodID onMessage = nullptr;
    std::unique_ptr<ReceiverEngine> engine;
};

EngineHandle* handleFrom(jlong handle)
{
    return reinterpret_cast<EngineHandle*>(handle);
}

std::string stringFrom(JNIEnv* env, jstring text)
{
    if (!text) {
        return {};
    }
    const char* characters = env->GetStringUTFChars(text, nullptr);
    std::string result(characters);
    env->ReleaseStringUTFChars(text, characters);
    return result;
}

/**
 * Aus dem Thread der Engine: CBOR-Nachricht an ItsEngine.onEngineMessage()
 */
void deliver(EngineHandle& handle, const cbor::Bytes& message)
{
    JNIEnv* env = attachedEnv();
    if (!env) {
        return;
    }
    jbyteArray bytes = env->NewByteArray(static_cast<jsize>(message.size()));
    if (!bytes) {
        env->ExceptionClear();
        return;
    }
    env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(message.size()), reinterpret_cast<const jbyte*>(message.data()));
    env->CallVoidMethod(handle.receiver, handle.onMessage, bytes);
    if (env->ExceptionCheck()) {
        // Eine Ausnahme in Kotlin darf die Engine nicht anhalten
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    // Der Thread kehrt nie nach Java zurück: lokale Referenzen selbst freigeben
    env->DeleteLocalRef(bytes);
}

std::string describeDiagnostics(const EngineDiagnostics& diagnostics)
{
    std::string text;
    if (diagnostics.espStatus) {
        const UsbStatusRecord& status = *diagnostics.espStatus;
        text += std::format("ESP: Firmware {0}.{1}.{2}, Protokoll {3}, {4} MHz, Funk {5}, App ab {6}\n",
                            status.firmwareMajor, status.firmwareMinor, status.firmwarePatch, status.protocolVersion,
                            status.channelMhz, status.radioReady ? "bereit" : "nicht bereit",
                            status.minimumAppVersionCode ? std::format("versionCode {}", *status.minimumAppVersionCode)
                                                         : std::string("beliebig"));
        text += std::format("ESP: {0} empfangen, {1} Warteschlange voll, {2} USB voll, Status vor {3:.1f} s\n",
                            status.receivedFrames, status.queueFull, status.usbFull,
                            diagnostics.espStatusAgeSeconds.value_or(0.0));
        if (const auto& radio = status.diagnostics) {
            text += std::format("ESP-Funk: {0} gesehen, {1} gestört, {2} nicht Broadcast, {3} falsche Länge, 11p {4}× erneuert\n",
                                radio->framesSeen, radio->rxErrors, radio->notBroadcast, radio->badLength, radio->phyReapplied);
        }
        if (const auto& transmit = status.transmit) {
            text += std::format("ESP-Senden: {0}, Freigabe {1}, Kanal {2} Promille geschätzt\n",
                                transmit->capable ? "eingebaut" : "nicht eingebaut",
                                transmit->enabled ? "ja" : "nein", transmit->channelBusyPermille);
            text += std::format("ESP-Senden: {0} gesendet, {1} Fehler; abgelehnt: {2} gesperrt, {3} zu früh, {4} Duty, {5} zu lang\n",
                                transmit->framesSent, transmit->sendErrors, transmit->rejectedDisabled,
                                transmit->rejectedTooSoon, transmit->rejectedDutyCycle, transmit->rejectedLength);
        }
    } else {
        text += "ESP: noch kein Status\n";
    }
    const UsbStreamStatistics& stream = diagnostics.link.stream;
    text += std::format("USB: {0} Datensätze; Fehler: {1} COBS, {2} CRC, {3} zu lang, {4} zu kurz, {5} unbekannt\n",
                        stream.records, stream.cobsErrors, stream.crcErrors, stream.oversized, stream.malformed,
                        stream.unknownType);
    std::string rejected;
    for (const auto& [reason, count] : diagnostics.link.rejected) {
        rejected += std::format(" {0}={1}", dot11RejectionKey(reason), count);
    }
    text += std::format("802.11: {0} mit falscher FCS, verworfen:{1}\n", diagnostics.link.fcsErrors,
                        rejected.empty() ? std::string(" –") : rejected);
    const ReceiverStatistics& receiver = diagnostics.receiver;
    text += std::format("Dekoder: {0} Rahmen, {1} CAM, {2} DENM, {3} SPATEM, {4} MAPEM\n", receiver.receivedFrames,
                        receiver.camCount, receiver.denmCount, receiver.spatemCount, receiver.mapemCount);
    if (const auto& sender = diagnostics.camSender) {
        text += std::format("Eigene CAM: Einstellung {0}, {1} erzeugt; Auslöser: {2} Strecke, {3} Kurs, {4} Tempo, {5} Zeitablauf\n",
                            diagnostics.transmitRequested ? "ein" : "aus", sender->sent, sender->byPosition,
                            sender->byHeading, sender->bySpeed, sender->byElapsed);
        text += std::format("Eigene CAM: nicht gesendet {0} (Güte {1}, veraltet {2}, zu früh {3}, unverändert {4})\n",
                            sender->suppressed(), sender->suppressedTooCoarse, sender->suppressedTooOld,
                            sender->suppressedTooSoon, sender->suppressedNoChange);
    }
    if (const auto& transmitter = diagnostics.transmitter) {
        text += std::format("Sendeweg: {0} Rahmen hinaus, {1} vom Router abgelehnt, {2} von DCC verworfen; DCC {3}, Abstand {4} ms\n",
                            transmitter->framesOut, transmitter->rejected, transmitter->droppedByDcc,
                            transmitter->dccState, transmitter->dccIntervalMs);
    }
    text += std::format("Dekoder: {0} nicht dekodierbar, {1} vom Router verworfen\n", receiver.undecodableCount,
                        receiver.routerDrops);
    text += std::format("Funk: {0}", diagnostics.radioUp ? "an" : "aus");
    return text;
}

/**
 * Link ohne Funk für den Selbsttest: verwirft Sendeanforderungen, liefert keine Rahmen
 */
class SilentLink : public FrameLink
{
public:
    void request(const vanetza::dcc::DataRequest&, std::unique_ptr<vanetza::ChunkPacket>) override { ++suppressed_; }
    void setIndicationCallback(IndicationCallback) override {}
    std::uint64_t receivedFrames() const override { return 0; }
    std::uint64_t suppressedTransmissions() const override { return suppressed_; }
    bool isUp() const override { return false; }

private:
    std::uint64_t suppressed_ = 0;
};

class FixedClock : public RuntimeDriver
{
public:
    FixedClock() : runtime_(vanetza::Clock::at(boost::posix_time::second_clock::universal_time())) {}

    vanetza::Runtime& runtime() override { return runtime_; }
    void schedule() override {}

private:
    vanetza::ManualRuntime runtime_;
};

class NoPosition : public vanetza::PositionProvider
{
public:
    const vanetza::PositionFix& position_fix() override { return fix_; }

private:
    vanetza::PositionFix fix_;
};

std::string selfTestReport()
{
    const auto camBytes = fixtures::fromHex(fixtures::realCarCamHex);
    const auto spatBytes = fixtures::fromHex(fixtures::spatemStraightGreenHex);
    const auto mapBytes = fixtures::fromHex(fixtures::mapemHex);
    const auto cam = decodeCam(camBytes.data(), camBytes.size());
    const auto spat = decodeSpatem(spatBytes.data(), spatBytes.size());
    const auto map = decodeMapem(mapBytes.data(), mapBytes.size());

    FixedClock clock;
    SilentLink link;
    NoPosition position;
    const ItsReceiver receiver(clock, link, position, false);

    const std::string camLine = cam ? std::format("CAM: Station {0}, {1:.0f} km/h", cam->stationId, cam->speedMps.value_or(0.0) * 3.6)
                                    : std::string("CAM: nicht dekodiert");
    const std::string spatLine = spat ? std::format("SPATEM: {0} Kreuzung(en)", spat->intersections.size())
                                      : std::string("SPATEM: nicht dekodiert");
    const std::string mapLine = map ? std::format("MAPEM: {0} Kreuzung(en)", map->intersections.size())
                                    : std::string("MAPEM: nicht dekodiert");
    return std::format("{0}\n{1}\n{2}\nGN-Router: aufgebaut, Funk {3}", camLine, spatLine, mapLine, receiver.radioUp() ? "an" : "aus");
}

} // namespace

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*)
{
    javaVm = vm;
    pthread_key_create(&detachKey, [](void*) { javaVm->DetachCurrentThread(); });
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT jstring JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_selfTest(JNIEnv* env, jobject)
{
    std::string report;
    try {
        report = selfTestReport();
    } catch (const std::exception& error) {
        report = std::format("Fehler: {0}", error.what());
    } catch (...) {
        // Keine Ausnahme darf über die JNI-Grenze, sonst beendet std::terminate die App
        report = "Fehler: unbekannte Ausnahme";
    }
    return env->NewStringUTF(report.c_str());
}

extern "C" JNIEXPORT jlong JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_create(
    JNIEnv* env, jobject, jstring mapFile, jstring mapDirectory, jboolean replayPositions, jobject receiver)
{
    auto handle = std::make_unique<EngineHandle>();
    const jclass receiverClass = env->GetObjectClass(receiver);
    handle->onMessage = env->GetMethodID(receiverClass, "onEngineMessage", "([B)V");
    env->DeleteLocalRef(receiverClass);
    if (!handle->onMessage) {
        // NoSuchMethodError steht schon an und geht nach Kotlin
        return 0;
    }
    handle->receiver = env->NewGlobalRef(receiver);

    ReceiverEngineSettings settings;
    settings.mapFile = stringFrom(env, mapFile);
    settings.mapDirectory = stringFrom(env, mapDirectory);
    // Nur bei der Wiedergabe: Die Position steckt dann im Strom selbst (docs/esp32.md, Typ 0x11)
    settings.replayPositionsFromStream = replayPositions == JNI_TRUE;
    /*
     * Die Engine richtet den Sendeweg ein, erzeugt aber erst Rahmen, wenn die App es einstellt –
     * und die darf das nur anbieten, wenn auch der angesteckte ESP senden kann (docs/senden.md).
     * Bei der Wiedergabe eines Mitschnitts bleibt es aus: Dort gibt es keinen ESP, und die
     * Positionen sind fremde.
     */
    settings.transmitAvailable = replayPositions != JNI_TRUE;
    try {
        EngineHandle* target = handle.get();
        handle->engine = std::make_unique<ReceiverEngine>(settings, [target](const cbor::Bytes& message) { deliver(*target, message); });
    } catch (const std::exception& error) {
        env->DeleteGlobalRef(handle->receiver);
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), error.what());
        return 0;
    } catch (...) {
        env->DeleteGlobalRef(handle->receiver);
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), "Engine nicht startbar");
        return 0;
    }
    return reinterpret_cast<jlong>(handle.release());
}

extern "C" JNIEXPORT void JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_destroy(JNIEnv* env, jobject, jlong handle)
{
    std::unique_ptr<EngineHandle> owned(handleFrom(handle));
    if (!owned) {
        return;
    }
    // Hält den Thread der Engine an – danach kommt kein Rückruf mehr
    owned->engine.reset();
    env->DeleteGlobalRef(owned->receiver);
}

extern "C" JNIEXPORT void JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_feedUsb(
    JNIEnv* env, jobject, jlong handle, jbyteArray bytes, jint length)
{
    jbyte* data = env->GetByteArrayElements(bytes, nullptr);
    const auto size = static_cast<std::size_t>(std::clamp<jint>(length, 0, env->GetArrayLength(bytes)));
    handleFrom(handle)->engine->feedUsb(std::span(reinterpret_cast<const std::uint8_t*>(data), size));
    // Die Engine hat kopiert: ohne Rückschreiben freigeben
    env->ReleaseByteArrayElements(bytes, data, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_receiveClientMessage(
    JNIEnv* env, jobject, jlong handle, jbyteArray message)
{
    jbyte* data = env->GetByteArrayElements(message, nullptr);
    const auto size = static_cast<std::size_t>(env->GetArrayLength(message));
    handleFrom(handle)->engine->receiveClientMessage(std::span(reinterpret_cast<const std::uint8_t*>(data), size));
    env->ReleaseByteArrayElements(message, data, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_rescanMaps(JNIEnv*, jobject, jlong handle)
{
    handleFrom(handle)->engine->rescanMaps();
}

extern "C" JNIEXPORT jstring JNICALL Java_app_pedalfunk_esp32_engine_NativeEngine_diagnostics(JNIEnv* env, jobject, jlong handle)
{
    const auto diagnostics = handleFrom(handle)->engine->diagnostics();
    if (!diagnostics) {
        return nullptr;
    }
    return env->NewStringUTF(describeDiagnostics(*diagnostics).c_str());
}
