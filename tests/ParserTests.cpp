#include "api/CoolerControlClient.h"
#include "models/CoolerControlModels.h"

#include <QByteArray>
#include <QCoreApplication>
#include <iostream>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line)
{
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr << '\n';
        ++g_failures;
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

void testHandshakeAndHealth()
{
    CHECK(ccqt::parseHandshake(R"({"shake":true})"));
    CHECK(!ccqt::parseHandshake(R"({"shake":false})"));
    CHECK(!ccqt::parseHandshake("not json"));

    const auto health = ccqt::parseHealth(
        R"({"status":"Runnable","details":{"uptime":"01:41:13","version":"5.1.1","warnings":1,"errors":0},"system":{"name":"testhost"}})");
    CHECK(health.has_value());
    CHECK(health->valid);
    CHECK(health->status == QLatin1String("Runnable"));
    CHECK(health->version == QLatin1String("5.1.1"));
    CHECK(health->uptime == QLatin1String("01:41:13"));
    CHECK(health->systemName == QLatin1String("testhost"));
    CHECK(health->warnings == 1);
    CHECK(health->errors == 0);

    CHECK(!ccqt::parseHealth("{}").has_value());
}

void testDevicesAndSorting()
{
    const QByteArray payload = R"json({
      "devices": [
        {
          "name": "spd5118",
          "type": "Hwmon",
          "type_index": 5,
          "uid": "uid-spd-5",
          "info": {
            "channels": {},
            "temps": { "temp1": { "label": "Temp1", "number": 1 } },
            "temp_min": 0,
            "temp_max": 150,
            "model": null,
            "driver_info": { "drv_type": "Kernel", "name": "spd5118", "version": "7.3.5", "locations": [] }
          }
        },
        {
          "name": "spd5118",
          "d_type": "Hwmon",
          "type_index": 6,
          "uid": "uid-spd-6",
          "info": {
            "channels": {},
            "temps": { "temp1": { "label": "Temp1", "number": 1 } },
            "temp_min": 0,
            "temp_max": 150,
            "model": null,
            "driver_info": { "drv_type": "Kernel", "name": "spd5118", "version": "7.3.5" }
          }
        },
        {
          "name": "hp",
          "type": "Hwmon",
          "type_index": 2,
          "uid": "uid-hp",
          "info": {
            "channels": {
              "fan10": { "label": null, "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true, "extension": null } },
              "fan2": { "label": null, "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true, "extension": null } },
              "fan1": { "label": null, "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true, "extension": null } }
            },
            "temps": {},
            "temp_min": 0,
            "temp_max": 150,
            "profile_min_length": 2,
            "profile_max_length": 21,
            "model": null,
            "driver_info": { "drv_type": "Kernel", "name": "hp-wmi", "version": "7.3.5" }
          }
        },
        {
          "name": "nvme",
          "type": "Hwmon",
          "type_index": 4,
          "uid": "uid-nvme",
          "info": {
            "channels": {},
            "temps": {
              "temp10": { "label": "Sensor 10", "number": 10 },
              "temp2": { "label": "Sensor 2", "number": 2 },
              "temp1": { "label": "Composite", "number": 1 }
            },
            "temp_min": 0,
            "temp_max": 150,
            "model": "NVMe Test Drive",
            "driver_info": { "drv_type": "Kernel" }
          }
        },
        {
          "name": "Test GPU",
          "type": "GPU",
          "type_index": 1,
          "uid": "uid-gpu",
          "info": {
            "channels": {
              "GPU Load": { "label": "GPU Load", "speed_options": null },
              "GPU Power": { "label": "GPU Power", "speed_options": null }
            },
            "temps": { "GPU Temp": { "label": "GPU Temp", "number": 1 } },
            "temp_min": 0,
            "temp_max": 150,
            "driver_info": { "drv_type": "NVML", "name": "nvml", "version": "620.0" }
          }
        }
      ]
    })json";

    auto parsed = ccqt::parseDevices(payload);
    CHECK(parsed.has_value());
    CHECK(parsed->size() == 5);

    const QByteArray ovPayload = R"json({
      "devices": {
        "uid-hp": {
          "name": "Laptop Fans",
          "channels": {
            "fan1": { "label": "Left Fan" }
          }
        }
      }
    })json";
    const ccqt::NameOverrides overrides = ccqt::parseOverrides(ovPayload);
    CHECK(overrides.size() == 1);

    ccqt::sortDevicesForDisplay(*parsed, overrides);
    // Controllable device comes first, then GPU, then Hwmon.
    CHECK(parsed->at(0).uid == QLatin1String("uid-hp"));
    CHECK(parsed->at(1).uid == QLatin1String("uid-gpu"));

    // Natural sorting on fan channels: fan1, fan2, fan10
    const auto& hp = parsed->at(0);
    CHECK(hp.hasControllableChannels());
    CHECK(hp.channels.size() == 3);
    CHECK(hp.channels.at(0).name == QLatin1String("fan1"));
    CHECK(hp.channels.at(1).name == QLatin1String("fan2"));
    CHECK(hp.channels.at(2).name == QLatin1String("fan10"));
    CHECK(hp.temps.isEmpty());
    CHECK(hp.profileMinLength == 2);
    CHECK(hp.profileMaxLength == 21);

    CHECK(ccqt::resolveDeviceDisplayName(hp, overrides) == QLatin1String("Laptop Fans"));
    CHECK(ccqt::resolveChannelDisplayName(hp.uid, QStringLiteral("fan1"), hp.channels.at(0).label, overrides)
          == QLatin1String("Left Fan"));
    CHECK(ccqt::resolveChannelDisplayName(hp.uid, QStringLiteral("fan2"), hp.channels.at(1).label, overrides)
          == QLatin1String("fan2"));

    // Duplicate detection for spd5118
    const QSet<QString> dups = ccqt::findDuplicateDeviceNames(*parsed, overrides);
    CHECK(dups.contains(QStringLiteral("spd5118")));
    CHECK(!dups.contains(QStringLiteral("NVMe Test Drive")));

    // Check d_type fallback on second spd5118 and numeric temp order on nvme
    for (const auto& d : *parsed) {
        if (d.uid == QLatin1String("uid-spd-6")) {
            CHECK(d.type == QLatin1String("Hwmon"));
            CHECK(ccqt::resolveDeviceDisplayName(d, overrides, true) == QLatin1String("spd5118 (#6)"));
        } else if (d.uid == QLatin1String("uid-nvme")) {
            CHECK(ccqt::resolveDeviceDisplayName(d, overrides) == QLatin1String("NVMe Test Drive"));
            CHECK(d.temps.size() == 3);
            CHECK(d.temps.at(0).name == QLatin1String("temp1"));
            CHECK(d.temps.at(1).name == QLatin1String("temp2"));
            CHECK(d.temps.at(2).name == QLatin1String("temp10"));
        } else if (d.uid == QLatin1String("uid-gpu")) {
            CHECK(!d.hasControllableChannels());
        }
    }
}

void testStatusParsing()
{
    const QByteArray payload = R"json({
      "devices": [
        {
          "type": "Hwmon",
          "type_index": 2,
          "uid": "uid-hp",
          "status_history": [
            {
              "timestamp": "2026-11-24T19:16:12+03:00",
              "channels": [{ "name": "fan1", "rpm": 1900, "duty": 25.0 }]
            },
            {
              "timestamp": "2026-11-24T19:16:13+03:00",
              "channels": [{ "name": "fan1", "rpm": 2200, "duty": 33.0 }]
            }
          ]
        },
        {
          "d_type": "GPU",
          "type_index": 1,
          "uid": "uid-gpu",
          "status_history": [
            {
              "timestamp": "2026-11-24T19:16:13+03:00",
              "temps": [{ "name": "GPU Temp", "temp": 76.5 }],
              "channels": [
                { "name": "GPU Load", "duty": 44.0 },
                { "name": "freq_graphics", "freq": 2385 },
                { "name": "GPU Power", "watts": 50.25 }
              ]
            }
          ]
        },
        {
          "type": "Hwmon",
          "type_index": 1,
          "uid": "uid-empty-history",
          "status_history": []
        }
      ]
    })json";

    const auto parsed = ccqt::parseStatus(payload);
    CHECK(parsed.has_value());
    CHECK(parsed->size() == 2); // uid-empty-history skipped safely

    const auto& hpSt = parsed->at(0);
    CHECK(hpSt.uid == QLatin1String("uid-hp"));
    CHECK(hpSt.timestamp == QLatin1String("2026-11-24T19:16:13+03:00"));
    CHECK(hpSt.temps.isEmpty()); // omitted temps array
    CHECK(hpSt.channels.size() == 1);
    CHECK(hpSt.channels.at(0).rpm == 2200u);
    CHECK(hpSt.channels.at(0).duty == 33.0);
    CHECK(!hpSt.channels.at(0).watts.has_value());

    const auto& gpuSt = parsed->at(1);
    CHECK(gpuSt.type == QLatin1String("GPU"));
    CHECK(gpuSt.temps.size() == 1);
    CHECK(gpuSt.temps.at(0).temp == 76.5);
    CHECK(gpuSt.channels.size() == 3);
    CHECK(gpuSt.channels.at(0).duty == 44.0);
    CHECK(!gpuSt.channels.at(0).rpm.has_value());
    CHECK(gpuSt.channels.at(1).freq == 2385u);
    CHECK(gpuSt.channels.at(2).watts == 50.25);
}

void testSettingsModesAndProfiles()
{
    const auto settings = ccqt::parseDeviceSettings(R"json({
      "settings": [
        { "channel_name": "fan1", "profile_uid": "p-graph" },
        { "channel_name": "fan2", "speed_fixed": 45 }
      ]
    })json");
    CHECK(settings.has_value());
    CHECK(settings->size() == 2);
    CHECK(settings->at(0).profileUid == QStringLiteral("p-graph"));
    CHECK(!settings->at(0).speedFixed.has_value());
    CHECK(settings->at(1).speedFixed == 45);
    CHECK(!settings->at(1).profileUid.has_value());

    const auto emptySettings = ccqt::parseDeviceSettings(R"({"settings":[]})");
    CHECK(emptySettings.has_value());
    CHECK(emptySettings->isEmpty());

    const auto emptyModes = ccqt::parseModes(R"({"modes":[]})");
    CHECK(emptyModes.has_value());
    CHECK(emptyModes->isEmpty());

    const auto modes = ccqt::parseModes(R"json({
      "modes": [
        {
          "uid": "mode-1",
          "name": "Silent",
          "device_settings": [
            ["uid-hp", [{ "channel_name": "fan1", "profile_uid": "p-graph" }]]
          ]
        }
      ]
    })json");
    CHECK(modes.has_value());
    CHECK(modes->size() == 1);
    CHECK(modes->at(0).name == QLatin1String("Silent"));
    CHECK(modes->at(0).deviceSettings.size() == 1);
    CHECK(modes->at(0).deviceSettings.at(0).deviceUid == QLatin1String("uid-hp"));
    CHECK(modes->at(0).deviceSettings.at(0).settings.at(0).profileUid == QStringLiteral("p-graph"));

    const auto activeNull = ccqt::parseActiveModes(R"({"current_mode_uid":null,"previous_mode_uid":null})");
    CHECK(activeNull.has_value());
    CHECK(activeNull->currentModeUid.isEmpty());
    CHECK(activeNull->previousModeUid.isEmpty());

    const auto activeSet = ccqt::parseActiveModes(R"({"current_mode_uid":"mode-1","previous_mode_uid":"mode-0"})");
    CHECK(activeSet.has_value());
    CHECK(activeSet->currentModeUid == QLatin1String("mode-1"));
    CHECK(activeSet->previousModeUid == QLatin1String("mode-0"));

    const auto profiles = ccqt::parseProfiles(R"json({
      "profiles": [
        { "uid": "0", "name": "Unmanaged", "function_uid": "0", "p_type": "Default" },
        { "uid": "p-fixed", "name": "Constant 50", "function_uid": "0", "p_type": "Fixed", "speed_fixed": 50 },
        {
          "uid": "p-graph",
          "name": "CPU Curve",
          "function_uid": "fn-1",
          "p_type": "Graph",
          "speed_profile": [[40.0, 20], [85.5, 100]],
          "temp_source": { "temp_name": "CPU Temp", "device_uid": "uid-cpu" },
          "temp_min": 35.0,
          "temp_max": 95.0
        },
        {
          "uid": "p-mix",
          "name": "Max Mix",
          "function_uid": "0",
          "p_type": "Mix",
          "member_profile_uids": ["p-fixed", "p-graph"],
          "mix_function_type": "Max"
        },
        {
          "uid": "p-overlay",
          "name": "Boost",
          "function_uid": "0",
          "p_type": "Overlay",
          "member_profile_uids": ["p-graph"],
          "offset_profile": [[50, 10]]
        }
      ]
    })json");
    CHECK(profiles.has_value());
    CHECK(profiles->size() == 5);
    CHECK(profiles->at(0).type == QLatin1String("Default"));
    CHECK(profiles->at(1).speedFixed == 50);
    CHECK(profiles->at(2).speedProfile.size() == 2);
    CHECK(profiles->at(2).tempSource.has_value());
    CHECK(profiles->at(2).tempSource->tempName == QLatin1String("CPU Temp"));
    CHECK(profiles->at(2).tempMin == 35.0);
    CHECK(profiles->at(2).tempMax == 95.0);
    CHECK(profiles->at(3).mixFunctionType == QLatin1String("Max"));
    CHECK(profiles->at(3).memberProfileUids.size() == 2);
    CHECK(profiles->at(4).type == QLatin1String("Overlay"));
    CHECK(profiles->at(4).offsetProfile.size() == 1);
    CHECK(profiles->at(4).offsetProfile.at(0).first == 50);
    CHECK(profiles->at(4).offsetProfile.at(0).second == 10);
}

void testFunctionsAndProfileSerialization()
{
    const QByteArray fnPayload = R"json({
      "functions": [
        {
          "uid": "0",
          "name": "Default Function",
          "f_type": "Identity",
          "duty_minimum": 2,
          "duty_maximum": 100,
          "step_size_min_decreasing": 0,
          "step_size_max_decreasing": 0,
          "threshold_hopping": true,
          "bypass_min_at_extremes": false
        },
        {
          "uid": "fn-std",
          "name": "Smooth Standard",
          "f_type": "Standard",
          "duty_minimum": 1,
          "duty_maximum": 15,
          "step_size_min_decreasing": 1,
          "step_size_max_decreasing": 10,
          "threshold_hopping": true,
          "bypass_min_at_extremes": true,
          "deviance": 2.5,
          "only_downward": true,
          "response_delay": 3
        }
      ]
    })json";

    const auto fns = ccqt::parseFunctions(fnPayload);
    CHECK(fns.has_value());
    CHECK(fns->size() == 2);
    CHECK(fns->at(0).uid == QLatin1String("0"));
    CHECK(fns->at(0).type == QLatin1String("Identity"));
    CHECK(!fns->at(0).deviance.has_value());
    CHECK(fns->at(1).type == QLatin1String("Standard"));
    CHECK(fns->at(1).dutyMinimum == 1);
    CHECK(fns->at(1).dutyMaximum == 15);
    CHECK(fns->at(1).bypassMinAtExtremes);
    CHECK(fns->at(1).deviance == 2.5);
    CHECK(fns->at(1).onlyDownward == true);
    CHECK(fns->at(1).responseDelay == 3);
    CHECK(!ccqt::parseFunctions("{\"functions\":null}").has_value());

    // Graph profile round-trip with sorting & rounding
    ccqt::ProfileInfo graph;
    graph.uid = QStringLiteral("p-graph");
    graph.name = QStringLiteral("Custom Curve");
    graph.functionUid = QStringLiteral("fn-std");
    graph.type = QStringLiteral("Graph");
    graph.tempMin = 30.0;
    graph.tempMax = 95.0;
    graph.tempSource = ccqt::TempSource{QStringLiteral("uid-cpu"), QStringLiteral("temp2")};
    graph.speedProfile = {{75.24, 65}, {40.0, 20}, {90.0, 100}};

    const QByteArray wrappedGraph = QByteArrayLiteral("{\"profiles\":[") + ccqt::serializeProfile(graph)
        + QByteArrayLiteral("]}");
    const auto parsedGraph = ccqt::parseProfiles(wrappedGraph);
    CHECK(parsedGraph.has_value());
    CHECK(parsedGraph->size() == 1);
    CHECK(parsedGraph->at(0).type == QLatin1String("Graph"));
    CHECK(parsedGraph->at(0).speedProfile.size() == 3);
    CHECK(parsedGraph->at(0).speedProfile.at(0).first == 40.0);
    CHECK(parsedGraph->at(0).speedProfile.at(1).first == 75.2);
    CHECK(parsedGraph->at(0).speedProfile.at(1).second == 65);
    CHECK(parsedGraph->at(0).speedProfile.at(2).first == 90.0);
    CHECK(parsedGraph->at(0).tempSource.has_value());
    CHECK(parsedGraph->at(0).tempSource->deviceUid == QLatin1String("uid-cpu"));

    // Fixed & Default & Mix & Overlay round-trip
    ccqt::ProfileInfo fixed;
    fixed.uid = QStringLiteral("p-fixed");
    fixed.name = QStringLiteral("Constant 55");
    fixed.functionUid = QStringLiteral("0");
    fixed.type = QStringLiteral("Fixed");
    fixed.speedFixed = 55;

    const auto parsedFixed = ccqt::parseProfiles(
        QByteArrayLiteral("{\"profiles\":[") + ccqt::serializeProfile(fixed) + QByteArrayLiteral("]}"));
    CHECK(parsedFixed.has_value() && parsedFixed->size() == 1);
    CHECK(parsedFixed->at(0).type == QLatin1String("Fixed"));
    CHECK(parsedFixed->at(0).speedFixed == 55);

    ccqt::ProfileInfo def;
    def.uid = QStringLiteral("0");
    def.name = QStringLiteral("Unmanaged");
    def.type = QStringLiteral("Default");
    const auto parsedDef = ccqt::parseProfiles(
        QByteArrayLiteral("{\"profiles\":[") + ccqt::serializeProfile(def) + QByteArrayLiteral("]}"));
    CHECK(parsedDef.has_value() && parsedDef->size() == 1);
    CHECK(parsedDef->at(0).type == QLatin1String("Default"));
    CHECK(parsedDef->at(0).functionUid == QLatin1String("0"));

    ccqt::ProfileInfo mix;
    mix.uid = QStringLiteral("p-mix");
    mix.name = QStringLiteral("Mix Max");
    mix.functionUid = QStringLiteral("0");
    mix.type = QStringLiteral("Mix");
    mix.memberProfileUids = {QStringLiteral("p-graph"), QStringLiteral("p-fixed")};
    mix.mixFunctionType = QStringLiteral("Max");
    const auto parsedMix = ccqt::parseProfiles(
        QByteArrayLiteral("{\"profiles\":[") + ccqt::serializeProfile(mix) + QByteArrayLiteral("]}"));
    CHECK(parsedMix.has_value() && parsedMix->size() == 1);
    CHECK(parsedMix->at(0).memberProfileUids.size() == 2);
    CHECK(parsedMix->at(0).mixFunctionType == QLatin1String("Max"));

    ccqt::ProfileInfo overlay;
    overlay.uid = QStringLiteral("p-ov");
    overlay.name = QStringLiteral("Overlay +5");
    overlay.functionUid = QStringLiteral("0");
    overlay.type = QStringLiteral("Overlay");
    overlay.memberProfileUids = {QStringLiteral("p-graph")};
    overlay.offsetProfile = {{40, 5}, {80, -3}};
    const auto parsedOv = ccqt::parseProfiles(
        QByteArrayLiteral("{\"profiles\":[") + ccqt::serializeProfile(overlay) + QByteArrayLiteral("]}"));
    CHECK(parsedOv.has_value() && parsedOv->size() == 1);
    CHECK(parsedOv->at(0).offsetProfile.size() == 2);
    CHECK(parsedOv->at(0).offsetProfile.at(1).second == -3);
}

void testInvalidInputs()
{
    CHECK(!ccqt::parseDevices("[]").has_value());
    CHECK(!ccqt::parseDevices("{broken").has_value());
    CHECK(!ccqt::parseStatus("null").has_value());
    CHECK(!ccqt::parseDeviceSettings("{}").has_value());
    CHECK(!ccqt::parseModes("{\"modes\":123}").has_value());
    CHECK(!ccqt::parseActiveModes("{}").has_value());
    CHECK(!ccqt::parseProfiles("{\"profiles\":null}").has_value());
    CHECK(ccqt::parseOverrides("invalid").isEmpty());
}

void testUrlAndTlsHelpers()
{
    QString norm;
    CHECK(ccqt::CoolerControlClient::isValidBaseUrl(QStringLiteral("http://localhost:11987/"), &norm));
    CHECK(norm == QLatin1String("http://localhost:11987"));
    CHECK(ccqt::CoolerControlClient::isValidBaseUrl(QStringLiteral("https://127.0.0.1:11987///"), &norm));
    CHECK(norm == QLatin1String("https://127.0.0.1:11987"));
    CHECK(!ccqt::CoolerControlClient::isValidBaseUrl(QStringLiteral("ftp://localhost:11987")));
    CHECK(!ccqt::CoolerControlClient::isValidBaseUrl(QStringLiteral("http://")));

    CHECK(ccqt::CoolerControlClient::isLocalHost(QStringLiteral("localhost")));
    CHECK(ccqt::CoolerControlClient::isLocalHost(QStringLiteral("LOCALHOST")));
    CHECK(ccqt::CoolerControlClient::isLocalHost(QStringLiteral("127.0.0.1")));
    CHECK(ccqt::CoolerControlClient::isLocalHost(QStringLiteral("::1")));
    CHECK(ccqt::CoolerControlClient::isLocalHost(QStringLiteral("[::1]")));
    CHECK(!ccqt::CoolerControlClient::isLocalHost(QStringLiteral("192.168.1.50")));
    CHECK(!ccqt::CoolerControlClient::isLocalHost(QStringLiteral("example.com")));
}

void testFractionalDutyAndBoundsSafety()
{
    // Qt6 QJsonValue::toInt() silently returns 0 for fractional numbers like 50.5.
    // Verify our parsers round via toDouble() + std::isfinite() + std::lround() instead.
    const auto settings = ccqt::parseDeviceSettings(R"json({
      "settings": [
        { "channel_name": "fan1", "speed_fixed": 50.5 },
        { "channel_name": "fan2", "speed_fixed": 99.6 },
        { "channel_name": "fan3", "speed_fixed": 150.2 },
        { "channel_name": "fan4", "speed_fixed": -12.3 }
      ]
    })json");
    CHECK(settings.has_value());
    CHECK(settings->size() == 4);
    CHECK(settings->at(0).speedFixed == 51);
    CHECK(settings->at(1).speedFixed == 100);
    CHECK(settings->at(2).speedFixed == 100);
    CHECK(settings->at(3).speedFixed == 0);

    const auto profiles = ccqt::parseProfiles(R"json({
      "profiles": [
        {
          "uid": "p-frac-fixed",
          "name": "Frac Fixed",
          "function_uid": "0",
          "p_type": "Fixed",
          "speed_fixed": 50.5
        },
        {
          "uid": "p-frac-graph",
          "name": "Frac Graph",
          "function_uid": "0",
          "p_type": "Graph",
          "speed_profile": [[40.0, 50.5], [70.0, 99.6], [85.0, 140.9], [95.0, -5.2]]
        },
        {
          "uid": "p-frac-overlay",
          "name": "Frac Overlay",
          "function_uid": "0",
          "p_type": "Overlay",
          "offset_profile": [[50.5, -3.6]]
        }
      ]
    })json");
    CHECK(profiles.has_value());
    CHECK(profiles->size() == 3);
    CHECK(profiles->at(0).speedFixed == 51);
    CHECK(profiles->at(1).speedProfile.size() == 4);
    CHECK(profiles->at(1).speedProfile.at(0).second == 51);
    CHECK(profiles->at(1).speedProfile.at(1).second == 100);
    CHECK(profiles->at(1).speedProfile.at(2).second == 100);
    CHECK(profiles->at(1).speedProfile.at(3).second == 0);
    CHECK(profiles->at(2).offsetProfile.size() == 1);
    CHECK(profiles->at(2).offsetProfile.at(0).first == 51);
    CHECK(profiles->at(2).offsetProfile.at(0).second == -4);

    // minDuty / maxDuty must be clamped to 0..100 (not 0..255), with maxDuty >= minDuty.
    const auto devs = ccqt::parseDevices(R"json({
      "devices": [
        {
          "name": "bounds-dev",
          "type": "Hwmon",
          "type_index": 1,
          "uid": "uid-bounds",
          "info": {
            "channels": {
              "fan1": { "speed_options": { "min_duty": -5, "max_duty": 255, "fixed_enabled": true } },
              "fan2": { "speed_options": { "min_duty": 120, "max_duty": 150, "fixed_enabled": true } },
              "fan3": { "speed_options": { "min_duty": 70, "max_duty": 30, "fixed_enabled": true } },
              "fan4": { "speed_options": { "min_duty": 19.6, "max_duty": 84.4, "fixed_enabled": true } }
            },
            "temps": {}
          }
        }
      ]
    })json");
    CHECK(devs.has_value() && devs->size() == 1);
    const auto& chs = devs->at(0).channels;
    CHECK(chs.size() == 4);
    CHECK(chs.at(0).speedOptions->minDuty == 0 && chs.at(0).speedOptions->maxDuty == 100);
    CHECK(chs.at(1).speedOptions->minDuty == 100 && chs.at(1).speedOptions->maxDuty == 100);
    CHECK(chs.at(2).speedOptions->minDuty == 70 && chs.at(2).speedOptions->maxDuty == 70);
    CHECK(chs.at(3).speedOptions->minDuty == 20 && chs.at(3).speedOptions->maxDuty == 84);

    // Non-finite JSON overflow (1e309) and invalid NaN/Infinity tokens must be rejected safely without UB.
    CHECK(!ccqt::parseStatus(R"({"devices":[{"type":"Hwmon","uid":"u","status_history":[{"temps":[{"name":"t","temp":1e309}]}]}]})").has_value());
    CHECK(!ccqt::parseStatus(R"({"devices":[{"type":"Hwmon","uid":"u","status_history":[{"temps":[{"name":"t","temp":NaN}]}]}]})").has_value());
    CHECK(!ccqt::parseStatus(R"({"devices":[{"type":"Hwmon","uid":"u","status_history":[{"temps":[{"name":"t","temp":Infinity}]}]}]})").has_value());

    // optionalU32 UB protection: > UINT32_MAX (4294967296, 1e20, 1e308) and negative values
    const auto st = ccqt::parseStatus(R"json({
      "devices": [
        {
          "type": "Hwmon",
          "type_index": 1,
          "uid": "uid-ub",
          "status_history": [
            {
              "timestamp": "2026-12-18T00:00:00Z",
              "temps": [
                { "name": "ok", "temp": 45.5 }
              ],
              "channels": [
                { "name": "max_ok", "rpm": 4294967295, "freq": 2400.4, "duty": 50.5 },
                { "name": "overflow", "rpm": 4294967296, "freq": 1e20, "duty": 100.0 },
                { "name": "huge_float", "rpm": 1e308, "freq": 4294967295.6 },
                { "name": "negative", "rpm": -5, "freq": -1.5, "watts": 12.5 }
              ]
            }
          ]
        }
      ]
    })json");
    CHECK(st.has_value() && st->size() == 1);
    if (st.has_value() && st->size() == 1) {
        CHECK(st->at(0).temps.size() == 1);
        CHECK(st->at(0).temps.at(0).name == QLatin1String("ok"));
        CHECK(st->at(0).channels.size() == 4);
        CHECK(st->at(0).channels.at(0).rpm == 4294967295u);
        CHECK(st->at(0).channels.at(0).freq == 2400u);
        CHECK(st->at(0).channels.at(0).duty == 50.5);
        CHECK(!st->at(0).channels.at(1).rpm.has_value());
        CHECK(!st->at(0).channels.at(1).freq.has_value());
        CHECK(!st->at(0).channels.at(2).rpm.has_value());
        CHECK(!st->at(0).channels.at(2).freq.has_value());
        CHECK(!st->at(0).channels.at(3).rpm.has_value());
        CHECK(!st->at(0).channels.at(3).freq.has_value());
        CHECK(st->at(0).channels.at(3).watts == 12.5);
    }

    // Fractional FunctionInfo duty fields
    const auto fns = ccqt::parseFunctions(R"json({
      "functions": [
        {
          "uid": "fn-frac",
          "name": "Frac",
          "f_type": "Standard",
          "duty_minimum": 2.4,
          "duty_maximum": 99.6
        }
      ]
    })json");
    CHECK(fns.has_value() && fns->size() == 1);
    CHECK(fns->at(0).dutyMinimum == 2);
    CHECK(fns->at(0).dutyMaximum == 100);
}

void testLocaleIndependentNaturalSorting()
{
    // Must produce fan1 < Fan2 < fan02 < fan10 < fan100 regardless of LC_ALL=C / POSIX locale.
    const QByteArray payload = R"json({
      "devices": [
        {
          "name": "Board 10",
          "type": "Hwmon",
          "type_index": 2,
          "uid": "uid-b10",
          "info": { "channels": {}, "temps": {} }
        },
        {
          "name": "Board 2",
          "type": "Hwmon",
          "type_index": 1,
          "uid": "uid-b2",
          "info": { "channels": {}, "temps": {} }
        },
        {
          "name": "Fan Controller",
          "type": "Hwmon",
          "type_index": 0,
          "uid": "uid-fc",
          "info": {
            "channels": {
              "fan100": { "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true } },
              "fan10": { "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true } },
              "fan02": { "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true } },
              "Fan2": { "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true } },
              "fan1": { "speed_options": { "min_duty": 0, "max_duty": 100, "fixed_enabled": true } }
            },
            "temps": {
              "temp10": { "label": "T10", "number": 0 },
              "temp2": { "label": "T2", "number": 0 },
              "temp1": { "label": "T1", "number": 0 }
            }
          }
        }
      ]
    })json";

    auto devs = ccqt::parseDevices(payload);
    CHECK(devs.has_value() && devs->size() == 3);
    if (!devs.has_value() || devs->size() != 3) {
        return;
    }

    ccqt::sortDevicesForDisplay(*devs, {});
    CHECK(devs->at(0).uid == QLatin1String("uid-fc"));
    CHECK(devs->at(1).uid == QLatin1String("uid-b2"));
    CHECK(devs->at(2).uid == QLatin1String("uid-b10"));

    const auto& chs = devs->at(0).channels;
    CHECK(chs.size() == 5);
    CHECK(chs.at(0).name == QLatin1String("fan1"));
    CHECK(chs.at(1).name == QLatin1String("Fan2"));
    CHECK(chs.at(2).name == QLatin1String("fan02"));
    CHECK(chs.at(3).name == QLatin1String("fan10"));
    CHECK(chs.at(4).name == QLatin1String("fan100"));

    const auto& temps = devs->at(0).temps;
    CHECK(temps.size() == 3);
    CHECK(temps.at(0).name == QLatin1String("temp1"));
    CHECK(temps.at(1).name == QLatin1String("temp2"));
    CHECK(temps.at(2).name == QLatin1String("temp10"));
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    testHandshakeAndHealth();
    testDevicesAndSorting();
    testStatusParsing();
    testSettingsModesAndProfiles();
    testFunctionsAndProfileSerialization();
    testInvalidInputs();
    testUrlAndTlsHelpers();
    testFractionalDutyAndBoundsSafety();
    testLocaleIndependentNaturalSorting();

    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed.\n";
        return 1;
    }
    std::cout << "All ParserTests passed.\n";
    return 0;
}
