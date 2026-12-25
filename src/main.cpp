#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {

enum class GamemodeType {
    Cube = 0,
    Ship = 1,
    Ball = 2,
    UFO = 3,
    Wave = 4,
    Robot = 5,
    Spider = 6,
    Swing = 7
};

struct GameplayProfile {
    int64_t totalClicks = 0;
    double avgCps = 3.4;
    double avgHoldMs = 140.0;
    double skillScore = 4.5; // 1.0 (Easy) -> 10.0 (Extreme)
    std::array<double, 8> modeWeights = {1.5, 1.2, 1.1, 1.0, 1.2, 0.9, 1.0, 0.9};

    static GameplayProfile load() {
        auto* mod = Mod::get();
        GameplayProfile p;
        p.totalClicks = mod->getSavedValue<int64_t>("gp-total-clicks", 0);
        p.avgCps = mod->getSavedValue<double>("gp-avg-cps", 3.4);
        p.avgHoldMs = mod->getSavedValue<double>("gp-avg-hold", 140.0);
        p.skillScore = mod->getSavedValue<double>("gp-skill-score", 4.5);
        for (size_t i = 0; i < 8; ++i) {
            p.modeWeights[i] = mod->getSavedValue<double>(fmt::format("gp-mode-{}", i), p.modeWeights[i]);
        }
        return p;
    }

    void save() const {
        auto* mod = Mod::get();
        mod->setSavedValue("gp-total-clicks", totalClicks);
        mod->setSavedValue("gp-avg-cps", avgCps);
        mod->setSavedValue("gp-avg-hold", avgHoldMs);
        mod->setSavedValue("gp-skill-score", skillScore);
        for (size_t i = 0; i < 8; ++i) {
            mod->setSavedValue(fmt::format("gp-mode-{}", i), modeWeights[i]);
        }
    }

    GamemodeType favoriteMode() const {
        size_t best = 0;
        for (size_t i = 1; i < modeWeights.size(); ++i) {
            if (modeWeights[i] > modeWeights[best]) best = i;
        }
        return static_cast<GamemodeType>(best);
    }

    static const char* modeName(GamemodeType m) {
        switch (m) {
            case GamemodeType::Cube: return "Cube";
            case GamemodeType::Ship: return "Ship";
            case GamemodeType::Ball: return "Ball";
            case GamemodeType::UFO: return "UFO";
            case GamemodeType::Wave: return "Wave";
            case GamemodeType::Robot: return "Robot";
            case GamemodeType::Spider: return "Spider";
            case GamemodeType::Swing: return "Swing";
        }
        return "Cube";
    }
};

struct TelemetryState {
    std::chrono::steady_clock::time_point runStart = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastClick = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point pressDown = std::chrono::steady_clock::now();
    bool hasLastClick = false;
    bool isHolding = false;
    int clicksThisRun = 0;
};

TelemetryState g_telemetry;

GamemodeType detectPlayerMode(PlayerObject* p) {
    if (!p) return GamemodeType::Cube;
    if (p->m_isShip) return GamemodeType::Ship;
    if (p->m_isBall) return GamemodeType::Ball;
    if (p->m_isBird) return GamemodeType::UFO;
    if (p->m_isDart) return GamemodeType::Wave;
    if (p->m_isRobot) return GamemodeType::Robot;
    if (p->m_isSpider) return GamemodeType::Spider;
    if (p->m_isSwing) return GamemodeType::Swing;
    return GamemodeType::Cube;
}

struct LibrarySongEntry {
    int songID = 0;
    std::string title;
    std::string artist;
};

void addUniqueSong(std::vector<LibrarySongEntry>& list, int songID, std::string title, std::string artist) {
    if (songID <= 0) return;
    for (auto& existing : list) {
        if (existing.songID == songID) {
            if (!title.empty() && existing.title.rfind("Song #", 0) == 0) {
                existing.title = std::move(title);
                existing.artist = std::move(artist);
            }
            return;
        }
    }
    if (title.empty()) title = fmt::format("Song #{}", songID);
    if (artist.empty()) artist = "In-Game Library";
    list.push_back({songID, std::move(title), std::move(artist)});
}

void extractSongInfoObject(std::vector<LibrarySongEntry>& list, CCObject* rawObj) {
    auto* songObj = typeinfo_cast<SongInfoObject*>(rawObj);
    if (!songObj) return;
    int id = 0;
    std::string title;
    std::string artist;
    if constexpr (requires(SongInfoObject* s) { s->m_songID; }) {
        id = songObj->m_songID;
    }
    if constexpr (requires(SongInfoObject* s) { s->m_songName; }) {
        title = std::string(songObj->m_songName);
    }
    if constexpr (requires(SongInfoObject* s) { s->m_artistName; }) {
        artist = std::string(songObj->m_artistName);
    }
    addUniqueSong(list, id, std::move(title), std::move(artist));
}

std::vector<LibrarySongEntry> fetchInGameLibrarySongs(int currentSongID) {
    std::vector<LibrarySongEntry> list;

    // 1. Always put the level's currently active custom/library song first
    if (currentSongID > 0) {
        addUniqueSong(list, currentSongID, fmt::format("Current Song #{}", currentSongID), "Selected Track");
    }

    // 2. Scan MusicDownloadManager safely across Windows & Android bindings
    if (auto* mdm = MusicDownloadManager::sharedState()) {
        if constexpr (requires(MusicDownloadManager* m) { m->getDownloadedSongs(); }) {
            if (auto* downloaded = mdm->getDownloadedSongs()) {
                for (auto* obj : CCArrayExt<CCObject*>(downloaded)) {
                    extractSongInfoObject(list, obj);
                }
            }
        }
        if constexpr (requires(MusicDownloadManager* m) { m->m_songIDDict; }) {
            if (mdm->m_songIDDict) {
                CCDictElement* el = nullptr;
                CCDICT_FOREACH(mdm->m_songIDDict, el) {
                    extractSongInfoObject(list, el->getObject());
                }
            }
        }
    }

    // 3. Scan songs used across your saved editor levels
    if (auto* llm = LocalLevelManager::sharedState()) {
        if constexpr (requires(LocalLevelManager* l) { l->m_localLevels; }) {
            if (llm->m_localLevels) {
                for (auto* lvl : CCArrayExt<GJGameLevel*>(llm->m_localLevels)) {
                    if (lvl && lvl->m_songID > 0) {
                        addUniqueSong(list, lvl->m_songID, fmt::format("Saved Level Song #{}", lvl->m_songID), "My Levels");
                    }
                }
            }
        }
    }

    // 4. Built-in Library / NCS / Newgrounds favorites so list is always populated
    addUniqueSong(list, 701013, "Whats A Future Funk?", "LemKuuja");
    addUniqueSong(list, 467339, "At the Speed of Light", "Dimrain47");
    addUniqueSong(list, 574484, "The Seven Seas", "F-777");
    addUniqueSong(list, 551596, "Classical VIP", "NightKilla");
    addUniqueSong(list, 10008368, "Mortals", "Warriyo (NCS)");
    addUniqueSong(list, 10004967, "Spectre", "Alan Walker (NCS)");

    return list;
}

struct PlacedObject {
    int id;
    float x;
    float y;
    float rotation = 0.f;
    float scale = 1.f;
    int zOrder = 0;
};

struct SongBeatMap {
    std::vector<float> beatTimesSec;
    bool fromGuidelines = false;
    int songID = 0;
    int startSpeedIdx = 0;
    int startModeIdx = 0;

    static SongBeatMap extract(LevelEditorLayer* editorLayer, float fallbackBpm) {
        SongBeatMap map;
        if (editorLayer && editorLayer->m_levelSettings) {
            auto* settings = editorLayer->m_levelSettings;
            map.songID = settings->m_songID;
            map.startSpeedIdx = static_cast<int>(settings->m_startSpeed);
            map.startModeIdx = std::clamp(settings->m_startMode, 0, 7);

            std::string raw = std::string(settings->m_guidelines);
            if (!raw.empty()) {
                std::stringstream ss(raw);
                std::string token;
                int idx = 0;
                while (std::getline(ss, token, '~')) {
                    if (idx % 2 == 0 && !token.empty()) {
                        try {
                            float t = std::stof(token);
                            if (t >= 0.2f && t <= 600.f) {
                                map.beatTimesSec.push_back(t);
                            }
                        } catch (...) {}
                    }
                    idx++;
                }
                std::sort(map.beatTimesSec.begin(), map.beatTimesSec.end());
                map.beatTimesSec.erase(
                    std::unique(map.beatTimesSec.begin(), map.beatTimesSec.end(), [](float a, float b) {
                        return std::abs(a - b) < 0.08f;
                    }),
                    map.beatTimesSec.end()
                );
                if (map.beatTimesSec.size() >= 8) {
                    map.fromGuidelines = true;
                }
            }
        }

        if (!map.fromGuidelines) {
            map.beatTimesSec.clear();
            float beatStep = 60.f / std::clamp(fallbackBpm, 80.f, 220.f);
            for (float t = 0.8f; t <= 120.f; t += beatStep) {
                map.beatTimesSec.push_back(t);
            }
        }
        return map;
    }
};

class LevelSynthesizer {
public:
    struct Config {
        bool withDeco = true;
        int lengthTier = 1;      // 0 = Short (~22s), 1 = Medium (~48s), 2 = Long (~82s)
        int difficultyMode = 0;  // 0 = Auto (Profile), 1 = Chill, 2 = Demon
        int bpmPreset = 0;       // 0 = Auto (128), 1 = 115, 2 = 128, 3 = 145, 4 = 174

        // Selectable Hazard Categories
        bool hazSpikes = true;
        bool hazSaws = true;
        bool hazGears = true;
        bool hazFire = true;
        bool hazThorns = true;
        bool hazMonsters = true;
    };

    static float speedUnitsPerSec(int speedIdx) {
        switch (speedIdx) {
            case 1: return 251.16f; // 0.5x
            case 0: return 311.58f; // 1x
            case 2: return 387.42f; // 2x
            case 3: return 468.00f; // 3x
            case 4: return 576.00f; // 4x
            default: return 311.58f;
        }
    }

    static std::string generate(const GameplayProfile& profile, const Config& cfg, const SongBeatMap& beatMap) {
        std::random_device rd;
        std::mt19937 rng(rd());
        std::uniform_real_distribution<double> unitDist(0.0, 1.0);

        double effectiveSkill = profile.skillScore;
        if (cfg.difficultyMode == 1) effectiveSkill = 2.4;
        else if (cfg.difficultyMode == 2) effectiveSkill = 8.4;

        double targetCps = std::clamp(profile.avgCps, 2.0, 7.2);
        if (cfg.difficultyMode == 1) targetCps = std::min(targetCps, 2.8);
        if (cfg.difficultyMode == 2) targetCps = std::max(targetCps, 5.0);

        float targetDurationSec = (cfg.lengthTier == 0) ? 22.f : (cfg.lengthTier == 1 ? 48.f : 82.f);
        constexpr float grid = 30.f;

        std::vector<PlacedObject> objects;
        objects.reserve(2800);

        auto addObj = [&](int id, float x, float y, float rot = 0.f, float scale = 1.f, int z = 0) {
            objects.push_back({id, x, y, rot, scale, z});
        };

        std::vector<int> enabledSurfaceHazards;
        if (cfg.hazSpikes) enabledSurfaceHazards.push_back(0);
        if (cfg.hazSaws) enabledSurfaceHazards.push_back(1);
        if (cfg.hazGears) enabledSurfaceHazards.push_back(2);
        if (cfg.hazFire) enabledSurfaceHazards.push_back(3);
        if (cfg.hazThorns) enabledSurfaceHazards.push_back(4);
        if (cfg.hazMonsters) enabledSurfaceHazards.push_back(5);

        std::vector<int> enabledAirHazards;
        if (cfg.hazSaws) enabledAirHazards.push_back(1);
        if (cfg.hazGears) enabledAirHazards.push_back(2);
        if (cfg.hazMonsters) enabledAirHazards.push_back(5);
        if (cfg.hazSpikes) enabledAirHazards.push_back(0);

        auto placeSurfaceHazard = [&](float hx, float surfaceY, bool inverted = false) {
            if (enabledSurfaceHazards.empty()) return;
            int choice = enabledSurfaceHazards[rng() % enabledSurfaceHazards.size()];
            float dir = inverted ? -1.f : 1.f;
            float baseRot = inverted ? 180.f : 0.f;

            switch (choice) {
                case 0: { // Spikes & Half-Spikes
                    if (effectiveSkill < 4.0) {
                        addObj(8, hx, surfaceY + 15.f * dir, baseRot, 1.f, 4);
                    } else {
                        addObj(8, hx - 12.f, surfaceY + 15.f * dir, baseRot, 1.f, 4);
                        addObj(39, hx + 15.f, surfaceY + 15.f * dir, baseRot, 1.f, 4);
                    }
                    break;
                }
                case 1: { // Sawblade
                    int sawId = (effectiveSkill > 6.5) ? 89 : 98;
                    addObj(sawId, hx, surfaceY + 6.f * dir, 0.f, 0.9f, 4);
                    break;
                }
                case 2: { // Mechanical Gear
                    int gearId = (effectiveSkill > 6.5) ? 1706 : 1707;
                    addObj(gearId, hx, surfaceY + 6.f * dir, 0.f, 0.9f, 4);
                    break;
                }
                case 3: { // Fire / Lava Pit Hazard
                    addObj(678, hx - 15.f, surfaceY + 10.f * dir, baseRot, 1.f, 4);
                    addObj(679, hx + 15.f, surfaceY + 10.f * dir, baseRot, 1.f, 4);
                    break;
                }
                case 4: { // Low Thorns / Pit Spikes
                    addObj(9, hx - 15.f, surfaceY + 15.f * dir, baseRot, 1.f, 4);
                    addObj(103, hx + 15.f, surfaceY + 15.f * dir, baseRot, 1.f, 4);
                    break;
                }
                case 5: { // Animated GD Monster Beast + Spike Teeth
                    int monsterId = 1584 + static_cast<int>(rng() % 3);
                    addObj(monsterId, hx, surfaceY + 18.f * dir, baseRot, 0.95f, 5);
                    addObj(39, hx, surfaceY + 15.f * dir, baseRot, 0.85f, 4);
                    break;
                }
            }
        };

        auto addStructure = [&](float startX, float endX, float topSurfaceY, bool isCeiling = false) {
            float snappedStart = std::floor(startX / grid) * grid + 15.f;
            float snappedEnd = std::ceil(endX / grid) * grid - 15.f;
            if (snappedEnd < snappedStart) snappedEnd = snappedStart;

            int cols = static_cast<int>(std::round((snappedEnd - snappedStart) / grid)) + 1;
            float surfaceBlockY = isCeiling ? (topSurfaceY + 15.f) : (topSurfaceY - 15.f);

            for (int c = 0; c < cols; ++c) {
                float bx = snappedStart + c * grid;

                if (!cfg.withDeco) {
                    addObj(4, bx, surfaceBlockY, 0.f, 1.f, 2);
                    if (!isCeiling && surfaceBlockY >= 75.f && (c == 0 || c == cols - 1)) {
                        addObj(4, bx, surfaceBlockY - grid, 0.f, 1.f, 1);
                    }
                } else {
                    addObj(1, bx, surfaceBlockY, 0.f, 1.f, 3);
                    addObj(505, bx, isCeiling ? (topSurfaceY - 2.f) : (topSurfaceY + 2.f), isCeiling ? 180.f : 0.f, 1.f, 5);
                    addObj(516, bx + 6.f, surfaceBlockY + (isCeiling ? -6.f : 6.f), isCeiling ? 180.f : 0.f, 1.f, 1);

                    float innerY = isCeiling ? (surfaceBlockY + grid) : (surfaceBlockY - grid);
                    if (innerY >= 15.f && innerY <= 600.f) {
                        addObj((c % 2 == 0) ? 7 : 2, bx, innerY, 0.f, 1.f, 2);
                        addObj(1011, bx, innerY, 90.f, 0.85f, 4);
                    }
                    if (!isCeiling && (c == 0 || c == cols - 1)) {
                        for (float py = innerY - grid; py >= 15.f; py -= grid) {
                            addObj(915, bx, py, 0.f, 1.f, 0);
                        }
                    }
                }
            }

            if (!isCeiling && surfaceBlockY > 75.f && cols >= 3) {
                addObj(289, snappedStart, surfaceBlockY - grid, 180.f, 1.f, 2);
                addObj(291, snappedEnd, surfaceBlockY - grid, 90.f, 1.f, 2);
            }
        };

        int curSpeedIdx = beatMap.startSpeedIdx;
        float curSpeed = speedUnitsPerSec(curSpeedIdx);
        GamemodeType curMode = static_cast<GamemodeType>(beatMap.startModeIdx);

        float curTime = 0.85f;
        float curX = curSpeed * curTime;
        float curY = 105.f;
        bool onCeiling = false;

        addStructure(0.f, curX + 90.f, 105.f, false);

        std::discrete_distribution<int> modeDist(profile.modeWeights.begin(), profile.modeWeights.end());
        size_t beatIdx = 0;
        int lastPattern = -1;
        int currentSection = 0;
        float nextModeSwitchTime = 6.5f;

        while (curTime < targetDurationSec) {
            float progress = curTime / targetDurationSec;
            int newSection = 0;
            if (progress < 0.18f) newSection = 0;
            else if (progress < 0.35f) newSection = 1;
            else if (progress < 0.68f) newSection = 2;
            else if (progress < 0.82f) newSection = 3;
            else newSection = 4;

            while (beatIdx + 1 < beatMap.beatTimesSec.size() && beatMap.beatTimesSec[beatIdx] < curTime) {
                beatIdx++;
            }
            float beatDelta = 0.45f;
            if (beatIdx + 1 < beatMap.beatTimesSec.size()) {
                beatDelta = std::clamp(beatMap.beatTimesSec[beatIdx + 1] - beatMap.beatTimesSec[beatIdx], 0.25f, 0.75f);
            }

            if (newSection != currentSection) {
                currentSection = newSection;
                int desiredSpeed = 0;
                int speedPortalId = 201;
                if (currentSection == 1) { desiredSpeed = 2; speedPortalId = 202; }
                else if (currentSection == 2) { desiredSpeed = (effectiveSkill > 6.5 ? 3 : 2); speedPortalId = (desiredSpeed == 3 ? 203 : 202); }
                else if (currentSection == 3) { desiredSpeed = 0; speedPortalId = 201; }
                else if (currentSection == 4) { desiredSpeed = 3; speedPortalId = 203; }

                if (desiredSpeed != curSpeedIdx) {
                    curSpeedIdx = desiredSpeed;
                    curSpeed = speedUnitsPerSec(curSpeedIdx);
                    addObj(speedPortalId, curX, curY + (onCeiling ? -30.f : 30.f), 0.f, 1.f, 6);
                }
            }

            if (curTime >= nextModeSwitchTime) {
                GamemodeType nextMode = static_cast<GamemodeType>(modeDist(rng));
                if (nextMode == curMode) {
                    nextMode = static_cast<GamemodeType>((static_cast<int>(curMode) + 1) % 8);
                }
                curMode = nextMode;
                onCeiling = false;
                curY = std::clamp(curY, 135.f, 285.f);

                int portalId = 12;
                switch (curMode) {
                    case GamemodeType::Cube: portalId = 12; break;
                    case GamemodeType::Ship: portalId = 13; break;
                    case GamemodeType::Ball: portalId = 47; break;
                    case GamemodeType::UFO: portalId = 111; break;
                    case GamemodeType::Wave: portalId = 660; break;
                    case GamemodeType::Robot: portalId = 745; break;
                    case GamemodeType::Spider: portalId = 1331; break;
                    case GamemodeType::Swing: portalId = 1933; break;
                }
                addObj(portalId, curX, curY + 30.f, 0.f, 1.f, 6);

                if (cfg.withDeco) {
                    addObj(913, curX, curY + 105.f, 0.f, 0.9f, 4);
                }

                float phraseLen = (currentSection == 2 || currentSection == 4) ? 5.5f : 7.5f;
                nextModeSwitchTime = curTime + phraseLen;
            }

            float minHumanDt = static_cast<float>(std::clamp(1.0 / targetCps, 0.24, 0.58));
            float stepDt = std::max(beatDelta, minHumanDt);

            if (curMode == GamemodeType::Cube || curMode == GamemodeType::Robot) {
                int pattern = static_cast<int>(rng() % 4);
                if (pattern == lastPattern) pattern = (pattern + 1) % 4;
                lastPattern = pattern;

                if (pattern == 0) {
                    float jumpDt = std::max(stepDt, 0.48f);
                    float dx = curSpeed * jumpDt;
                    float dy = (curY < 240.f && unitDist(rng) < 0.65) ? 60.f : -60.f;
                    if (curY + dy < 105.f) dy = 60.f;
                    if (curY + dy > 420.f) dy = -60.f;

                    float landX = curX + dx;
                    float landY = curY + dy;
                    float deckWidth = (currentSection == 2) ? 90.f : 150.f;

                    addStructure(landX - 30.f, landX + deckWidth, landY, false);

                    if (!enabledAirHazards.empty() && unitDist(rng) < 0.65) {
                        int airChoice = enabledAirHazards[rng() % enabledAirHazards.size()];
                        float gapX = curX + dx * 0.5f;
                        float gapY = std::min(curY, landY) - 42.f;
                        if (airChoice == 1) addObj(88, gapX, gapY, 0.f, 0.85f, 2);
                        else if (airChoice == 2) addObj(1705, gapX, gapY, 0.f, 0.85f, 2);
                        else if (airChoice == 5) addObj(1585, gapX, gapY + 12.f, 0.f, 0.9f, 3);
                    }

                    curX = landX + deckWidth;
                    curY = landY;
                    curTime += (dx + deckWidth) / curSpeed;
                } else if (pattern == 1) {
                    float padApproach = 90.f;
                    addStructure(curX, curX + padApproach, curY, false);

                    bool highPad = (curY <= 300.f);
                    int padId = highPad ? 35 : 140;
                    float launchDy = highPad ? 120.f : 60.f;
                    float airDt = highPad ? 0.72f : 0.54f;

                    addObj(padId, curX + padApproach - 15.f, curY + 6.f, 0.f, 1.f, 5);
                    if (cfg.withDeco) {
                        addObj(913, curX + padApproach - 15.f, curY + 55.f, 90.f, 0.8f, 4);
                    }

                    float landX = curX + padApproach + curSpeed * airDt;
                    float landY = std::clamp(curY + launchDy, 105.f, 450.f);
                    addStructure(landX - 30.f, landX + 120.f, landY, false);

                    curX = landX + 120.f;
                    curY = landY;
                    curTime += (padApproach + curSpeed * airDt + 120.f) / curSpeed;
                } else if (pattern == 2) {
                    float orb1Dt = std::max(stepDt, 0.44f);
                    float orb1X = curX + curSpeed * orb1Dt;
                    float orb1Y = curY + 45.f;
                    addObj(36, orb1X, orb1Y, 0.f, 1.f, 5);

                    float orb2Dt = std::max(stepDt, 0.42f);
                    float orb2X = orb1X + curSpeed * orb2Dt;
                    float orb2Y = orb1Y + 45.f;
                    int secondOrb = (unitDist(rng) < 0.55) ? 141 : 36;
                    addObj(secondOrb, orb2X, orb2Y, 0.f, 1.f, 5);

                    float landX = orb2X + curSpeed * 0.48f;
                    float landY = std::clamp(orb2Y - 15.f, 135.f, 450.f);
                    addStructure(landX - 30.f, landX + 120.f, landY, false);

                    curX = landX + 120.f;
                    curY = landY;
                    curTime += (curSpeed * (orb1Dt + orb2Dt + 0.48f) + 120.f) / curSpeed;
                } else {
                    float runDt = std::max(stepDt * 1.4f, 0.78f);
                    float runLen = std::max(240.f, curSpeed * runDt);
                    addStructure(curX, curX + runLen, curY, false);

                    float hazardX = curX + runLen * 0.55f;
                    placeSurfaceHazard(hazardX, curY, false);

                    curX += runLen;
                    curTime += runLen / curSpeed;
                }
            } else if (curMode == GamemodeType::Ship || curMode == GamemodeType::UFO ||
                       curMode == GamemodeType::Wave || curMode == GamemodeType::Swing) {
                float segLen = 150.f;
                float waveFreq = (currentSection == 2 || currentSection == 4) ? 0.0032 : 0.0020;
                float targetY = 225.f + static_cast<float>(std::sin(curX * waveFreq) * 120.f);
                float maxSlope = segLen * 0.50f;
                float nextY = std::clamp(targetY, curY - maxSlope, curY + maxSlope);
                nextY = std::clamp(nextY, 135.f, 375.f);

                float halfGap = static_cast<float>(std::clamp(145.0 - effectiveSkill * 5.5, 85.0, 145.0));
                if (curMode == GamemodeType::Wave) halfGap += 15.f;

                float floorY = std::max(45.f, nextY - halfGap);
                float ceilY = nextY + halfGap;

                addStructure(curX, curX + segLen, floorY, false);
                addStructure(curX, curX + segLen, ceilY, true);

                if (!enabledAirHazards.empty() && static_cast<int>(curX / segLen) % 3 == 0) {
                    bool topWall = (static_cast<int>(curX / segLen) % 2 == 0);
                    float wallY = topWall ? ceilY : floorY;
                    float dir = topWall ? -1.f : 1.f;
                    int airChoice = enabledAirHazards[rng() % enabledAirHazards.size()];

                    if (airChoice == 1) {
                        addObj(89, curX + segLen * 0.5f, wallY + 12.f * dir, 0.f, 0.85f, 4);
                    } else if (airChoice == 2) {
                        addObj(1706, curX + segLen * 0.5f, wallY + 12.f * dir, 0.f, 0.85f, 4);
                    } else if (airChoice == 5) {
                        addObj(1584, curX + segLen * 0.5f, wallY + 18.f * dir, topWall ? 180.f : 0.f, 0.9f, 5);
                    } else {
                        addObj(8, curX + segLen * 0.5f, wallY + 15.f * dir, topWall ? 180.f : 0.f, 1.f, 4);
                    }
                }

                curX += segLen;
                curY = nextY;
                curTime += segLen / curSpeed;
            } else {
                float spanDt = std::max(stepDt * 1.15f, 0.55f);
                float spanLen = std::max(180.f, curSpeed * spanDt);
                float floorY = 105.f;
                float ceilY = 315.f;

                addStructure(curX, curX + spanLen, floorY, false);
                addStructure(curX, curX + spanLen, ceilY, true);

                float midX = curX + spanLen * 0.5f;
                if (onCeiling) {
                    placeSurfaceHazard(midX, ceilY, true);
                    if (cfg.withDeco) addObj(913, midX, (floorY + ceilY) * 0.5f, -90.f, 0.8f, 3);
                    onCeiling = false;
                    curY = floorY;
                } else {
                    placeSurfaceHazard(midX, floorY, false);
                    if (cfg.withDeco) addObj(913, midX, (floorY + ceilY) * 0.5f, 90.f, 0.8f, 3);
                    onCeiling = true;
                    curY = ceilY;
                }

                curX += spanLen;
                curTime += spanLen / curSpeed;
            }
        }

        addStructure(curX, curX + 450.f, 105.f, false);

        std::ostringstream ss;
        for (const auto& obj : objects) {
            ss << "1," << obj.id
               << ",2," << obj.x
               << ",3," << obj.y;
            if (obj.rotation != 0.f) ss << ",6," << obj.rotation;
            if (obj.scale != 1.f) ss << ",32," << obj.scale;
            if (obj.zOrder != 0) ss << ",25," << obj.zOrder;
            ss << ";";
        }
        return ss.str();
    }
};

class SmartGenPopup : public geode::Popup {
protected:
    EditorUI* m_editorUI = nullptr;
    LevelSynthesizer::Config m_config;
    std::vector<LibrarySongEntry> m_librarySongs;
    int m_selectedSongIdx = 0;

    CCLabelBMFont* m_songLabel = nullptr;
    CCLabelBMFont* m_decoLabel = nullptr;
    CCLabelBMFont* m_lenLabel = nullptr;
    CCLabelBMFont* m_diffLabel = nullptr;
    CCLabelBMFont* m_bpmLabel = nullptr;

    CCLabelBMFont* m_spikeLabel = nullptr;
    CCLabelBMFont* m_sawLabel = nullptr;
    CCLabelBMFont* m_gearLabel = nullptr;
    CCLabelBMFont* m_fireLabel = nullptr;
    CCLabelBMFont* m_thornLabel = nullptr;
    CCLabelBMFont* m_monsterLabel = nullptr;

    void updateSongDisplay() {
        if (!m_songLabel || m_librarySongs.empty()) return;
        const auto& s = m_librarySongs[m_selectedSongIdx];
        auto text = fmt::format("Song ({}/{}): {} - {} (#{})",
            m_selectedSongIdx + 1,
            m_librarySongs.size(),
            s.title,
            s.artist,
            s.songID
        );
        m_songLabel->setString(text.c_str());
        m_songLabel->limitLabelWidth(290.f, 0.64f, 0.35f);

        if (m_editorUI && m_editorUI->m_editorLayer && m_editorUI->m_editorLayer->m_levelSettings) {
            m_editorUI->m_editorLayer->m_levelSettings->m_songID = s.songID;
            m_editorUI->m_editorLayer->m_levelSettings->m_audioTrack = 0;
        }
    }

    bool init(EditorUI* editorUI) {
        if (!Popup::init(430.f, 315.f)) {
            return false;
        }
        m_editorUI = editorUI;
        this->setTitle("Smart Gameplay Generator v3.1");

        auto profile = GameplayProfile::load();
        int currentSongID = (editorUI && editorUI->m_editorLayer && editorUI->m_editorLayer->m_levelSettings)
            ? editorUI->m_editorLayer->m_levelSettings->m_songID
            : 0;

        m_librarySongs = fetchInGameLibrarySongs(currentSongID);
        for (size_t i = 0; i < m_librarySongs.size(); ++i) {
            if (m_librarySongs[i].songID == currentSongID) {
                m_selectedSongIdx = static_cast<int>(i);
                break;
            }
        }

        auto beatMap = SongBeatMap::extract(editorUI ? editorUI->m_editorLayer : nullptr, 128.f);
        auto winSize = m_mainLayer->getContentSize();
        float cx = winSize.width / 2.f;

        std::string syncInfo = beatMap.fromGuidelines
            ? fmt::format("{} Beat Lines Synced", beatMap.beatTimesSec.size())
            : "BPM Preset Sync";
        auto statsText = fmt::format(
            "Skill: {:.1f}/10  |  Speed: {:.1f} CPS  |  Best: {}  |  {}",
            profile.skillScore,
            profile.avgCps,
            GameplayProfile::modeName(profile.favoriteMode()),
            syncInfo
        );
        auto statsLabel = CCLabelBMFont::create(statsText.c_str(), "chatFont.fnt");
        statsLabel->setScale(0.62f);
        statsLabel->setPosition({cx, winSize.height - 52.f});
        m_mainLayer->addChild(statsLabel);

        auto prevSpr = ButtonSprite::create("<", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        prevSpr->setScale(0.55f);
        auto prevBtn = CCMenuItemSpriteExtra::create(prevSpr, this, menu_selector(SmartGenPopup::onPrevSong));
        prevBtn->setPosition({cx - 172.f, winSize.height - 84.f});
        m_buttonMenu->addChild(prevBtn);

        m_songLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_songLabel->setPosition({cx, winSize.height - 84.f});
        m_mainLayer->addChild(m_songLabel);
        updateSongDisplay();

        auto nextSpr = ButtonSprite::create(">", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        nextSpr->setScale(0.55f);
        auto nextBtn = CCMenuItemSpriteExtra::create(nextSpr, this, menu_selector(SmartGenPopup::onNextSong));
        nextBtn->setPosition({cx + 172.f, winSize.height - 84.f});
        m_buttonMenu->addChild(nextBtn);

        auto decoSpr = ButtonSprite::create("Style: With Deco", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        decoSpr->setScale(0.58f);
        m_decoLabel = decoSpr->m_label;
        auto decoBtn = CCMenuItemSpriteExtra::create(decoSpr, this, menu_selector(SmartGenPopup::onToggleDeco));
        decoBtn->setPosition({cx - 95.f, winSize.height - 122.f});
        m_buttonMenu->addChild(decoBtn);

        auto lenSpr = ButtonSprite::create("Length: Medium", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        lenSpr->setScale(0.58f);
        m_lenLabel = lenSpr->m_label;
        auto lenBtn = CCMenuItemSpriteExtra::create(lenSpr, this, menu_selector(SmartGenPopup::onToggleLength));
        lenBtn->setPosition({cx + 95.f, winSize.height - 122.f});
        m_buttonMenu->addChild(lenBtn);

        auto diffSpr = ButtonSprite::create("Difficulty: Auto", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        diffSpr->setScale(0.58f);
        m_diffLabel = diffSpr->m_label;
        auto diffBtn = CCMenuItemSpriteExtra::create(diffSpr, this, menu_selector(SmartGenPopup::onToggleDiff));
        diffBtn->setPosition({cx - 95.f, winSize.height - 158.f});
        m_buttonMenu->addChild(diffBtn);

        auto bpmSpr = ButtonSprite::create("Sync: Auto (128)", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        bpmSpr->setScale(0.58f);
        m_bpmLabel = bpmSpr->m_label;
        auto bpmBtn = CCMenuItemSpriteExtra::create(bpmSpr, this, menu_selector(SmartGenPopup::onToggleBpm));
        bpmBtn->setPosition({cx + 95.f, winSize.height - 158.f});
        m_buttonMenu->addChild(bpmBtn);

        auto hazHeader = CCLabelBMFont::create("Choose Hazards (Tap to Toggle):", "chatFont.fnt");
        hazHeader->setScale(0.65f);
        hazHeader->setPosition({cx, winSize.height - 188.f});
        m_mainLayer->addChild(hazHeader);

        auto makeHazBtn = [&](const char* text, float x, float y, SEL_MenuHandler cb, CCLabelBMFont*& outLbl) {
            auto spr = ButtonSprite::create(text, "goldFont.fnt", "GJ_button_06.png", 0.7f);
            spr->setScale(0.52f);
            outLbl = spr->m_label;
            auto btn = CCMenuItemSpriteExtra::create(spr, this, cb);
            btn->setPosition({x, y});
            m_buttonMenu->addChild(btn);
        };

        makeHazBtn("Spikes: ON", cx - 130.f, winSize.height - 214.f, menu_selector(SmartGenPopup::onToggleSpikes), m_spikeLabel);
        makeHazBtn("Saws: ON", cx, winSize.height - 214.f, menu_selector(SmartGenPopup::onToggleSaws), m_sawLabel);
        makeHazBtn("Gears: ON", cx + 130.f, winSize.height - 214.f, menu_selector(SmartGenPopup::onToggleGears), m_gearLabel);

        makeHazBtn("Fire: ON", cx - 130.f, winSize.height - 246.f, menu_selector(SmartGenPopup::onToggleFire), m_fireLabel);
        makeHazBtn("Thorns: ON", cx, winSize.height - 246.f, menu_selector(SmartGenPopup::onToggleThorns), m_thornLabel);
        makeHazBtn("Monsters: ON", cx + 130.f, winSize.height - 246.f, menu_selector(SmartGenPopup::onToggleMonsters), m_monsterLabel);

        auto genSpr = ButtonSprite::create("Generate Level", "goldFont.fnt", "GJ_button_01.png", 0.85f);
        genSpr->setScale(0.76f);
        auto genBtn = CCMenuItemSpriteExtra::create(genSpr, this, menu_selector(SmartGenPopup::onGenerate));
        genBtn->setPosition({cx, 28.f});
        m_buttonMenu->addChild(genBtn);

        return true;
    }

    void onPrevSong(CCObject*) {
        if (m_librarySongs.empty()) return;
        m_selectedSongIdx = (m_selectedSongIdx - 1 + static_cast<int>(m_librarySongs.size())) % static_cast<int>(m_librarySongs.size());
        updateSongDisplay();
    }

    void onNextSong(CCObject*) {
        if (m_librarySongs.empty()) return;
        m_selectedSongIdx = (m_selectedSongIdx + 1) % static_cast<int>(m_librarySongs.size());
        updateSongDisplay();
    }

    void onToggleDeco(CCObject*) {
        m_config.withDeco = !m_config.withDeco;
        if (m_decoLabel) m_decoLabel->setString(m_config.withDeco ? "Style: With Deco" : "Style: Layout Only");
    }

    void onToggleLength(CCObject*) {
        m_config.lengthTier = (m_config.lengthTier + 1) % 3;
        if (m_lenLabel) {
            const char* names[] = {"Length: Short", "Length: Medium", "Length: Long"};
            m_lenLabel->setString(names[m_config.lengthTier]);
        }
    }

    void onToggleDiff(CCObject*) {
        m_config.difficultyMode = (m_config.difficultyMode + 1) % 3;
        if (m_diffLabel) {
            const char* names[] = {"Difficulty: Auto", "Difficulty: Chill", "Difficulty: Demon"};
            m_diffLabel->setString(names[m_config.difficultyMode]);
        }
    }

    void onToggleBpm(CCObject*) {
        m_config.bpmPreset = (m_config.bpmPreset + 1) % 5;
        if (m_bpmLabel) {
            const char* names[] = {"Sync: Auto (128)", "Sync: 115 BPM", "Sync: 128 BPM", "Sync: 145 BPM", "Sync: 174 BPM"};
            m_bpmLabel->setString(names[m_config.bpmPreset]);
        }
    }

    void onToggleSpikes(CCObject*) {
        m_config.hazSpikes = !m_config.hazSpikes;
        if (m_spikeLabel) m_spikeLabel->setString(m_config.hazSpikes ? "Spikes: ON" : "Spikes: OFF");
    }

    void onToggleSaws(CCObject*) {
        m_config.hazSaws = !m_config.hazSaws;
        if (m_sawLabel) m_sawLabel->setString(m_config.hazSaws ? "Saws: ON" : "Saws: OFF");
    }

    void onToggleGears(CCObject*) {
        m_config.hazGears = !m_config.hazGears;
        if (m_gearLabel) m_gearLabel->setString(m_config.hazGears ? "Gears: ON" : "Gears: OFF");
    }

    void onToggleFire(CCObject*) {
        m_config.hazFire = !m_config.hazFire;
        if (m_fireLabel) m_fireLabel->setString(m_config.hazFire ? "Fire: ON" : "Fire: OFF");
    }

    void onToggleThorns(CCObject*) {
        m_config.hazThorns = !m_config.hazThorns;
        if (m_thornLabel) m_thornLabel->setString(m_config.hazThorns ? "Thorns: ON" : "Thorns: OFF");
    }

    void onToggleMonsters(CCObject*) {
        m_config.hazMonsters = !m_config.hazMonsters;
        if (m_monsterLabel) m_monsterLabel->setString(m_config.hazMonsters ? "Monsters: ON" : "Monsters: OFF");
    }

    void onGenerate(CCObject*) {
        if (!m_editorUI || !m_editorUI->m_editorLayer) return;

        float fallbackBpms[] = {128.f, 115.f, 128.f, 145.f, 174.f};
        auto profile = GameplayProfile::load();
        auto beatMap = SongBeatMap::extract(m_editorUI->m_editorLayer, fallbackBpms[m_config.bpmPreset]);
        std::string levelStr = LevelSynthesizer::generate(profile, m_config, beatMap);

        auto createdObjs = m_editorUI->m_editorLayer->createObjectsFromString(levelStr, false, false);
        if (createdObjs && createdObjs->count() > 0) {
            m_editorUI->selectObjects(createdObjs, true);
            Notification::create(
                fmt::format(
                    "Built {} objs ({}{})!",
                    createdObjs->count(),
                    m_config.withDeco ? "Deco" : "Layout",
                    beatMap.fromGuidelines ? " + Song Sync" : ""
                ),
                NotificationIcon::Success
            )->show();
        }

        this->onClose(nullptr);
    }

public:
    static SmartGenPopup* create(EditorUI* editorUI) {
        auto ret = new SmartGenPopup();
        if (ret && ret->init(editorUI)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

} // namespace

class $modify(TelemetryPlayerObject, PlayerObject) {
    bool pushButton(PlayerButton button) {
        bool res = PlayerObject::pushButton(button);
        if (button == PlayerButton::Jump && m_gameLayer && typeinfo_cast<PlayLayer*>(m_gameLayer)) {
            auto now = std::chrono::steady_clock::now();
            auto profile = GameplayProfile::load();

            if (g_telemetry.hasLastClick) {
                double dtSec = std::chrono::duration<double>(now - g_telemetry.lastClick).count();
                if (dtSec > 0.05 && dtSec < 2.5) {
                    double instantCps = 1.0 / dtSec;
                    profile.avgCps = profile.avgCps * 0.92 + instantCps * 0.08;
                }
            }

            g_telemetry.lastClick = now;
            g_telemetry.pressDown = now;
            g_telemetry.hasLastClick = true;
            g_telemetry.isHolding = true;
            g_telemetry.clicksThisRun++;

            profile.totalClicks++;
            size_t modeIdx = static_cast<size_t>(detectPlayerMode(this));
            profile.modeWeights[modeIdx] = std::min(10.0, profile.modeWeights[modeIdx] + 0.02);
            profile.save();
        }
        return res;
    }

    bool releaseButton(PlayerButton button) {
        bool res = PlayerObject::releaseButton(button);
        if (button == PlayerButton::Jump && g_telemetry.isHolding && m_gameLayer && typeinfo_cast<PlayLayer*>(m_gameLayer)) {
            auto now = std::chrono::steady_clock::now();
            double holdMs = std::chrono::duration<double, std::milli>(now - g_telemetry.pressDown).count();
            if (holdMs > 15.0 && holdMs < 3000.0) {
                auto profile = GameplayProfile::load();
                profile.avgHoldMs = profile.avgHoldMs * 0.90 + holdMs * 0.10;
                profile.save();
            }
            g_telemetry.isHolding = false;
        }
        return res;
    }
};

class $modify(TelemetryPlayLayer, PlayLayer) {
    void resetLevel() {
        PlayLayer::resetLevel();
        g_telemetry.runStart = std::chrono::steady_clock::now();
        g_telemetry.hasLastClick = false;
        g_telemetry.isHolding = false;
        g_telemetry.clicksThisRun = 0;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        if (player == m_player1) {
            double survivedSec = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - g_telemetry.runStart
            ).count();

            if (g_telemetry.clicksThisRun >= 3) {
                auto profile = GameplayProfile::load();
                if (survivedSec > 6.0) {
                    profile.skillScore = std::min(10.0, profile.skillScore + 0.15);
                } else if (survivedSec < 2.0) {
                    profile.skillScore = std::max(1.0, profile.skillScore - 0.10);
                }
                profile.save();
            }
        }
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        auto profile = GameplayProfile::load();
        profile.skillScore = std::min(10.0, profile.skillScore + 0.40);
        profile.save();
    }
};

class $modify(SmartGenEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) {
            return false;
        }

        auto spr = ButtonSprite::create("Smart Gen", "goldFont.fnt", "GJ_button_01.png", 0.8f);
        spr->setScale(0.42f);

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(SmartGenEditorUI::onOpenSmartGen)
        );
        btn->setID("smart-gen-btn"_spr);

        if (auto menu = this->getChildByID("editor-buttons-menu")) {
            menu->addChild(btn);
            menu->updateLayout();
        }

        return true;
    }

    void onOpenSmartGen(CCObject*) {
        if (auto popup = SmartGenPopup::create(this)) {
            popup->show();
        }
    }
};
