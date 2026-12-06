// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

import java.io.File
import java.time.LocalDateTime
import java.time.ZoneOffset
import java.time.format.DateTimeFormatter
import java.util.Properties

plugins {
    id("com.android.application")
}

// Repository-Wurzel (android/ liegt darunter)
val repositoryRoot = rootProject.projectDir.parentFile

/**
 * Kurzer Commit-Hash des Arbeitsbaums, damit sich eine installierte APK einem Stand zuordnen lässt.
 *
 * Gelesen wird direkt aus .git – ein Aufruf von "git" wäre eine Abhängigkeit, die im Build-Container
 * nicht zugesichert ist. Fehlt das Verzeichnis (Quellen ohne Repository), bleibt die Kennung leer.
 */
val gitShortHash: String = run {
    val gitDir = repositoryRoot.resolve(".git")
    if (!gitDir.exists()) return@run ""
    // Bei einem Worktree steht in .git eine Datei mit dem Pfad des echten Verzeichnisses
    val realGitDir = if (gitDir.isFile) {
        val pointer = gitDir.readText().substringAfter("gitdir:", "").trim()
        if (pointer.isEmpty()) return@run "" else File(pointer).takeIf { it.isDirectory } ?: return@run ""
    } else {
        gitDir
    }
    val head = realGitDir.resolve("HEAD").takeIf { it.isFile }?.readText()?.trim() ?: return@run ""
    val hash = if (head.startsWith("ref:")) {
        val ref = head.removePrefix("ref:").trim()
        realGitDir.resolve(ref).takeIf { it.isFile }?.readText()?.trim()
            // Nach "git gc" stehen Refs nicht mehr einzeln, sondern gesammelt
            ?: realGitDir.resolve("packed-refs").takeIf { it.isFile }?.readLines()
                ?.firstOrNull { it.endsWith(" $ref") }?.substringBefore(" ")
    } else {
        // Abgelöster HEAD: Der Hash steht direkt drin
        head
    }
    hash?.take(7).orEmpty()
}

/**
 * Firmware-Stand aus firmware/esp32c5/main/version.h – die einzige Stelle, an der er steht.
 * Die App vergleicht ihn mit dem, was der angesteckte ESP meldet (FirmwareState).
 */
val bundledFirmwareVersion: String = run {
    val header = repositoryRoot.resolve("firmware/esp32c5/main/version.h")
    check(header.isFile) { "firmware/esp32c5/main/version.h fehlt – ohne sie gibt es keine Soll-Version" }
    val content = header.readText()
    listOf("MAJOR", "MINOR", "PATCH").joinToString(".") { part ->
        val match = Regex("#define FIRMWARE_VERSION_$part\\s+(\\d+)").find(content)
        checkNotNull(match) { "FIRMWARE_VERSION_$part fehlt in version.h" }.groupValues[1]
    }
}

val legalAssetsDirectory = layout.buildDirectory.dir("generated/legal-assets")
val firmwareAssetsDirectory = layout.buildDirectory.dir("generated/firmware-assets")
val firmwareDistDirectory = repositoryRoot.resolve("dist/pedalfunk-esp32c5")

/**
 * Version aus der App-Beschreibung eines ESP-IDF-Images (esp_app_desc_t ab Offset 0x20:
 * Magic 0xABCD5432, danach 16 Byte, dann die Version als Text)
 */
fun appDescriptionVersion(image: File): String {
    val head = image.inputStream().use { it.readNBytes(0x50) }
    check(head.size == 0x50) { "Firmware-Image zu kurz: $image" }
    val magic = (0 until 4).sumOf { (head[0x20 + it].toInt() and 0xFF).toLong() shl (8 * it) }
    check(magic == 0xABCD5432L) { "Keine App-Beschreibung in $image" }
    return String(head, 0x30, 32).substringBefore('\u0000')
}

val keystoreProperties = Properties().apply {
    val file = repositoryRoot.resolve("build/android/keystore.properties")
    if (file.isFile) {
        file.inputStream().use { load(it) }
    }
}

android {
    namespace = "app.pedalfunk.esp32"
    compileSdk = 36
    // NDK und CMake legt docker/android/Dockerfile fest;
    // außerhalb des Containers baut die native Bibliothek nicht
    providers.environmentVariable("ANDROID_NDK_VERSION").orNull?.let { ndkVersion = it }

    defaultConfig {
        applicationId = "app.pedalfunk.esp32"
        minSdk = 34
        targetSdk = 36
        versionCode = 1
        versionName = "0.1.0"
        // Kartenserver der Karten-Verteilung (docs/karten-verteilung.md); darunter liegt v2/index.json
        buildConfigField("String", "MAPS_BASE_URL", "\"https://mapdownload.pedalfunk.app\"")
        // Zum Erkennen der installierten APK (Einstellungen)
        buildConfigField("String", "BUILD_TIME", "\"${LocalDateTime.now(ZoneOffset.UTC).format(DateTimeFormatter.ofPattern("dd.MM.yyyy HH:mm"))} UTC\"")
        // Commit, aus dem gebaut wurde; leer, wenn ohne Repository gebaut
        buildConfigField("String", "GIT_HASH", "\"$gitShortHash\"")
        // Firmware-Stand, den diese App für den ESP32 vorsieht (firmware/esp32c5/main/version.h)
        buildConfigField("String", "FIRMWARE_VERSION", "\"$bundledFirmwareVersion\"")
        // Die vorgebauten Abhängigkeiten der nativen Bibliothek laufen erst ab dieser API-Stufe
        providers.environmentVariable("ANDROID_DEPS_API").orNull?.toInt()?.let { depsApi ->
            check((minSdk ?: 0) >= depsApi) { "minSdk $minSdk liegt unter der API-Stufe $depsApi der nativen Abhängigkeiten (docker/android)" }
        }
        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                // Vanetza und die vorgebauten Abhängigkeiten liegen im Container build-android
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DCITSBIKE_SOURCE_DIR=${repositoryRoot.resolve("src").path}",
                    "-DVANETZA_SOURCE_DIR=${providers.environmentVariable("VANETZA_SOURCE_DIR").getOrElse("")}",
                    "-DANDROID_DEPS_DIR=${providers.environmentVariable("ANDROID_DEPS_DIR").getOrElse("")}",
                )
            }
        }
    }

    buildFeatures {
        buildConfig = true
    }

    // Native Bibliothek libitsengine.so (docs/plan-esp32.md, Stufe 4)
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            providers.environmentVariable("ANDROID_CMAKE_VERSION").orNull?.let { version = it }
        }
    }

    signingConfigs {
        create("release") {
            if (keystoreProperties.isNotEmpty()) {
                storeFile = file(keystoreProperties.getProperty("storeFile"))
                storePassword = keystoreProperties.getProperty("storePassword")
                keyAlias = keystoreProperties.getProperty("keyAlias")
                keyPassword = keystoreProperties.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("release")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    sourceSets {
        // Symbol-Anzeige aus src/public – eine Quelle für Pi-Browser und App
        getByName("main").assets.directories.add(repositoryRoot.resolve("src/public").path)
        // Lizenztexte, siehe copyLegalAssets
        getByName("main").assets.directories.add(legalAssetsDirectory.get().asFile.path)
        // Firmware des ESP32 zum Flashen aus der App, siehe copyFirmwareAssets
        getByName("main").assets.directories.add(firmwareAssetsDirectory.get().asFile.path)
        // Gemeinsame Protokoll-Testvektoren mit its-rx
        getByName("test").resources.directories.add(repositoryRoot.resolve("src/tests/fixtures").path)
    }

    testOptions {
        unitTests.isReturnDefaultValues = true
    }
}

/**
 * Lizenztext und NOTICE aus der Repository-Wurzel als Assets (legal/…) für die Lizenzseite der App –
 * so gibt es den Text nur einmal. Sync statt Copy: keine Reste aus früheren Builds.
 *
 * Dazu die Lizenztexte der nativen Bibliothek (legal/third-party/…) aus dem Container build-android:
 * Vanetza aus dessen Quellen, die übrigen vom Bau der Abhängigkeiten (docker/android/build-native-deps.sh).
 */
val copyLegalAssets = tasks.register<Sync>("copyLegalAssets") {
    val thirdPartyLicenseFiles = listOf("vanetza.txt", "asn1c.txt", "boost.txt", "geographiclib.txt")
    val thirdPartyDirectory = legalAssetsDirectory.map { it.dir("legal/third-party") }

    from(repositoryRoot.resolve("LICENSE"), repositoryRoot.resolve("NOTICE"))
    providers.environmentVariable("VANETZA_SOURCE_DIR").orNull?.let { vanetzaDirectory ->
        from(File(vanetzaDirectory, "LICENSE.md")) {
            into("third-party")
            rename { "vanetza.txt" }
        }
    }
    providers.environmentVariable("ANDROID_DEPS_DIR").orNull?.let { depsDirectory ->
        from(File(depsDirectory, "licenses")) { into("third-party") }
    }
    into(legalAssetsDirectory.map { it.dir("legal") })

    // Die Bibliothek ist statisch gelinkt: ohne diese Texte keine APK (LGPL, BSD, MIT)
    doLast {
        val missing = thirdPartyLicenseFiles.filterNot { thirdPartyDirectory.get().file(it).asFile.isFile }
        if (missing.isNotEmpty()) {
            throw GradleException("Lizenztexte fehlen: ${missing.joinToString()} – Build im Container build-android")
        }
    }
}
tasks.named("preBuild") { dependsOn(copyLegalAssets) }

/**
 * Die gebaute Firmware als Assets (firmware/…), damit die App einen ESP ohne Rechner flashen kann
 * (docs/esp32.md, Abschnitt „Firmware aus der App"). Gebaut wird sie mit
 * `docker compose run --rm build-firmware`.
 *
 * Geprüft wird, dass die Bilder vollständig sind und zum Quellstand passen – sonst brächte die App
 * eine Firmware mit, die nicht die ihre ist. Die Version steht in der App-Beschreibung von ESP-IDF
 * (esp_app_desc_t ab Offset 0x20 des Images).
 */
val copyFirmwareAssets = tasks.register<Sync>("copyFirmwareAssets") {
    val images = listOf("bootloader/bootloader.bin", "partition_table/partition-table.bin", "pedalfunk-esp32c5.bin")
    val target = firmwareAssetsDirectory.map { it.dir("firmware") }

    // Sonst gilt der Task als aktuell, solange dist/ sich nicht rührt – und die Prüfung unten
    // liefe nach einer Änderung in version.h gar nicht
    inputs.property("firmwareVersion", bundledFirmwareVersion)

    from(firmwareDistDirectory) {
        include("flash_args")
        include("*.bin")
        include("bootloader/*.bin")
        include("partition_table/*.bin")
    }
    into(target)

    doLast {
        val directory = target.get().asFile
        val missing = (images + "flash_args").filterNot { directory.resolve(it).isFile }
        if (missing.isNotEmpty()) {
            throw GradleException(
                "Firmware fehlt: ${missing.joinToString()} – erst 'docker compose run --rm build-firmware'")
        }
        val built = appDescriptionVersion(directory.resolve("pedalfunk-esp32c5.bin"))
        if (built != bundledFirmwareVersion) {
            throw GradleException(
                "Firmware in dist/ ist $built, version.h sagt $bundledFirmwareVersion – neu bauen mit " +
                    "'docker compose run --rm build-firmware'")
        }
    }
}
tasks.named("preBuild") { dependsOn(copyFirmwareAssets) }

dependencies {
    implementation("androidx.core:core-ktx:1.17.0")
    implementation("androidx.drawerlayout:drawerlayout:1.2.0")
    implementation("androidx.webkit:webkit:1.17.1")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.11.0")
    implementation("com.google.android.gms:play-services-location:21.4.0")

    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20260814")
}
