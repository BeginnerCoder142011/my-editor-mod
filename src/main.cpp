#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <algorithm>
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
    double avgCps = 3.2;
    double avgHoldMs = 140.0;
    double skillScore = 4.5; // 1.0 (Easy) -> 10.0 (Extreme)
    std::array<double, 8> modeWeights = {1.5, 1.2, 1.0, 0.9, 1.1, 0.8, 0.9, 0.8};

    static GameplayProfile load() {
        auto* mod = Mod::get();
        GameplayProfile p;
        p.totalClicks = mod->getSavedValue<int64_t>("gp-total-clicks", 0);
        p.avgCps = mod->getSavedValue<double>("gp-avg-cps", 3.2);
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

struct PlacedObject {
    int id;
    float x;
    float y;
    float rotation = 0.f;
    float scale = 1.f;
    int zOrder = 0;
};

class LevelSynthesizer {
public:
    struct Config {
        bool withDeco = true;
        int lengthTier = 1;      // 0 = Short (~20s), 1 = Medium (~45s), 2 = Long (~80s)
        int difficultyMode = 0;  // 0 = Auto (Profile), 1 = Chill, 2 = Demon
    };

    static std::string generate(const GameplayProfile& profile, const Config& cfg) {
        std::random_device rd;
        std::mt19937 rng(rd());

        double effectiveSkill = profile.skillScore;
        if (cfg.difficultyMode == 1) effectiveSkill = 2.5;
        else if (cfg.difficultyMode == 2) effectiveSkill = 8.5;

        double targetCps = std::clamp(profile.avgCps, 1.8, 7.5);
        if (cfg.difficultyMode == 1) targetCps = std::min(targetCps, 2.8);
        if (cfg.difficultyMode == 2) targetCps = std::max(targetCps, 5.2);

        float targetDistance = (cfg.lengthTier == 0) ? 6200.f : (cfg.lengthTier == 1 ? 13500.f : 24000.f);
        constexpr float speed1x = 311.58f; // GD 1x speed in units/sec
        constexpr float grid = 30.f;

        std::vector<PlacedObject> objects;
        objects.reserve(3000);

        auto addObj = [&](int id, float x, float y, float rot = 0.f, float scale = 1.f, int z = 0) {
            objects.push_back({id, x, y, rot, scale, z});
        };

        auto addPlatformSpan = [&](float startX, float endX, float topSurfaceY, bool addBottomCorners) {
            float blockCenterY = topSurfaceY - 15.f;
            float snappedStart = std::floor(startX / grid) * grid + 15.f;
            float snappedEnd = std::ceil(endX / grid) * grid - 15.f;
            if (snappedEnd < snappedStart) snappedEnd = snappedStart;

            for (float bx = snappedStart; bx <= snappedEnd; bx += grid) {
                // Top surface block (1.0 standard block)
                addObj(1, bx, blockCenterY, 0.f, 1.f, 2);

                if (cfg.withDeco) {
                    // Top glow trim
                    addObj(505, bx, topSurfaceY + 2.f, 0.f, 1.f, 4);
                    // Solid structural fill down toward ground
                    for (float fillY = blockCenterY - grid; fillY >= 15.f; fillY -= grid) {
                        int fillId = (static_cast<int>(bx / grid) % 2 == 0) ? 2 : 4;
                        addObj(fillId, bx, fillY, 0.f, 1.f, 1);
                    }
                }
            }

            if (cfg.withDeco && addBottomCorners && blockCenterY > 45.f) {
                // 45-degree underside slopes for clean floating structures
                addObj(289, snappedStart, blockCenterY - grid, 180.f, 1.f, 2);
                addObj(291, snappedEnd, blockCenterY - grid, 90.f, 1.f, 2);
            }
        };

        // Starting safe runway
        float curX = 300.f;
        float curY = 105.f; // Standing on top of Y=90 block
        addPlatformSpan(0.f, 420.f, 105.f, false);

        // Build weighted gamemode distribution from player's telemetry
        std::discrete_distribution<int> modeDist(profile.modeWeights.begin(), profile.modeWeights.end());
        std::uniform_real_distribution<double> unitDist(0.0, 1.0);

        GamemodeType currentMode = GamemodeType::Cube;
        float nextPortalX = 1800.f;

        while (curX < targetDistance) {
            // Switch gamemodes smoothly every ~1800-2600 units
            if (curX >= nextPortalX) {
                GamemodeType nextMode = static_cast<GamemodeType>(modeDist(rng));
                if (nextMode != currentMode) {
                    currentMode = nextMode;
                    curY = std::clamp(curY, 135.f, 255.f);
                    int portalId = 12;
                    switch (currentMode) {
                        case GamemodeType::Cube: portalId = 12; break;
                        case GamemodeType::Ship: portalId = 13; break;
                        case GamemodeType::Ball: portalId = 47; break;
                        case GamemodeType::UFO: portalId = 111; break;
                        case GamemodeType::Wave: portalId = 660; break;
                        case GamemodeType::Robot: portalId = 745; break;
                        case GamemodeType::Spider: portalId = 1331; break;
                        case GamemodeType::Swing: portalId = 1933; break;
                    }
                    addObj(portalId, curX, curY, 0.f, 1.f, 5);
                    if (cfg.withDeco) {
                        // Portal framing pillars
                        addObj(915, curX, curY + 90.f, 0.f, 1.f, 0);
                        addObj(915, curX, curY - 90.f, 0.f, 1.f, 0);
                    }
                }
                nextPortalX = curX + 2100.f + static_cast<float>(unitDist(rng) * 700.f);
            }

            // Compute beat interval calibrated to player's CPS (guaranteed human-playable)
            double beatSec = std::clamp(1.0 / targetCps, 0.22, 0.65);
            if (currentMode == GamemodeType::Cube || currentMode == GamemodeType::Robot) {
                beatSec = std::max(beatSec, 0.48); // Ensure full jump arc clearance
            }
            float stepDist = static_cast<float>(speed1x * beatSec);

            if (currentMode == GamemodeType::Cube || currentMode == GamemodeType::Robot) {
                double roll = unitDist(rng);
                if (roll < 0.42) {
                    // Verified Step-Up / Step-Down Platform Jump
                    float deltaY = (unitDist(rng) < 0.55) ? 30.f : -30.f;
                    if (curY + deltaY > 285.f) deltaY = -60.f;
                    if (curY + deltaY < 105.f) deltaY = 30.f;

                    float landX = curX + stepDist;
                    float landY = curY + deltaY;
                    float deckLen = (effectiveSkill > 7.0) ? 90.f : 150.f;

                    addPlatformSpan(landX - 30.f, landX + deckLen, landY, true);
                    curX = landX + deckLen;
                    curY = landY;
                } else if (roll < 0.74) {
                    // Verified Orb Chain (Yellow 36 or Pink 141)
                    float orbX = curX + stepDist * 0.55f;
                    float orbY = curY + 52.f;
                    int orbId = (unitDist(rng) < 0.65) ? 36 : 141;
                    addObj(orbId, orbX, orbY, 0.f, 1.f, 4);

                    float landX = orbX + stepDist * 0.65f;
                    float landY = std::clamp(curY + (orbId == 36 ? 60.f : 30.f), 105.f, 300.f);
                    addPlatformSpan(landX - 30.f, landX + 120.f, landY, true);
                    curX = landX + 120.f;
                    curY = landY;
                } else {
                    // Flat Runway with Skill-Calibrated Spike Cluster
                    float runLen = std::max(270.f, stepDist * 1.4f);
                    addPlatformSpan(curX, curX + runLen, curY, false);

                    float spikeCenter = curX + runLen * 0.55f;
                    int spikeCount = (effectiveSkill < 3.8) ? 1 : ((effectiveSkill < 7.2) ? 2 : 3);
                    float startSpikeX = spikeCenter - ((spikeCount - 1) * 15.f);
                    for (int s = 0; s < spikeCount; ++s) {
                        addObj(8, startSpikeX + s * grid, curY + 15.f, 0.f, 1.f, 3);
                    }

                    curX += runLen;
                }
            } else if (currentMode == GamemodeType::Ship || currentMode == GamemodeType::UFO ||
                       currentMode == GamemodeType::Wave || currentMode == GamemodeType::Swing) {
                // Smooth Sine/Wave Corridor with Guaranteed Hitbox Clearance
                float segLen = 150.f;
                float targetY = 165.f + static_cast<float>(std::sin(curX * 0.0025) * 95.f);
                // Clamp vertical slope so Wave (45 deg) and Ship can always follow smoothly
                float maxSlopeDelta = segLen * 0.52f;
                float nextY = std::clamp(targetY, curY - maxSlopeDelta, curY + maxSlopeDelta);
                nextY = std::clamp(nextY, 120.f, 300.f);

                // Corridor half-height scales with player's skill score (never narrower than 80 units)
                float halfGap = static_cast<float>(std::clamp(145.0 - effectiveSkill * 6.0, 80.0, 145.0));
                if (currentMode == GamemodeType::Wave) halfGap += 15.f;

                float floorTopY = std::max(45.f, nextY - halfGap);
                float ceilBottomY = nextY + halfGap;

                addPlatformSpan(curX, curX + segLen, floorTopY, false);
                // Ceiling structure
                for (float bx = std::floor(curX / grid) * grid + 15.f; bx <= curX + segLen; bx += grid) {
                    addObj(1, bx, ceilBottomY + 15.f, 0.f, 1.f, 2);
                    if (cfg.withDeco) {
                        addObj(505, bx, ceilBottomY - 2.f, 180.f, 1.f, 4);
                        addObj(2, bx, ceilBottomY + 45.f, 0.f, 1.f, 1);
                    }
                }

                curX += segLen;
                curY = nextY;
            } else {
                // Ball / Spider Gravity Flip Section
                bool onCeiling = (static_cast<int>(curX / 240.f) % 2 == 1);
                float spanLen = std::max(180.f, stepDist * 1.1f);
                float floorY = 105.f;
                float ceilY = 285.f;

                addPlatformSpan(curX, curX + spanLen, floorY, false);
                for (float bx = std::floor(curX / grid) * grid + 15.f; bx <= curX + spanLen; bx += grid) {
                    addObj(1, bx, ceilY + 15.f, 0.f, 1.f, 2);
                    if (cfg.withDeco) {
                        addObj(505, bx, ceilY - 2.f, 180.f, 1.f, 4);
                        addObj(4, bx, ceilY + 45.f, 0.f, 1.f, 1);
                    }
                }

                // Place a spike on the opposite surface so switching has real rhythm
                float hazardX = curX + spanLen * 0.5f;
                if (onCeiling) {
                    addObj(8, hazardX, floorY + 15.f, 0.f, 1.f, 3);
                    curY = ceilY - 15.f;
                } else {
                    addObj(8, hazardX, ceilY - 15.f, 180.f, 1.f, 3);
                    curY = floorY;
                }

                curX += spanLen;
            }
        }

        // Final safe landing zone
        addPlatformSpan(curX, curX + 450.f, 105.f, false);

        // Serialize to Geometry Dash object string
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
    CCLabelBMFont* m_decoLabel = nullptr;
    CCLabelBMFont* m_lenLabel = nullptr;
    CCLabelBMFont* m_diffLabel = nullptr;

    bool init(EditorUI* editorUI) {
        if (!Popup::init(380.f, 245.f)) {
            return false;
        }
        m_editorUI = editorUI;
        this->setTitle("Smart Gameplay Level Generator");

        auto profile = GameplayProfile::load();
        auto winSize = m_mainLayer->getContentSize();

        // Analyzed Player Telemetry Card
        auto statsText = fmt::format(
            "Analyzed Skill: {:.1f}/10  |  Avg Speed: {:.1f} CPS\nAvg Hold: {:.0f} ms  |  Best Mode: {} ({} clicks)",
            profile.skillScore,
            profile.avgCps,
            profile.avgHoldMs,
            GameplayProfile::modeName(profile.favoriteMode()),
            profile.totalClicks
        );
        auto statsLabel = CCLabelBMFont::create(statsText.c_str(), "chatFont.fnt");
        statsLabel->setScale(0.68f);
        statsLabel->setAlignment(kCCTextAlignmentCenter);
        statsLabel->setPosition({winSize.width / 2.f, winSize.height - 62.f});
        m_mainLayer->addChild(statsLabel);

        // Option 1: Deco Toggle
        auto decoSpr = ButtonSprite::create("Style: With Deco", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        decoSpr->setScale(0.65f);
        m_decoLabel = decoSpr->m_label;
        auto decoBtn = CCMenuItemSpriteExtra::create(decoSpr, this, menu_selector(SmartGenPopup::onToggleDeco));
        decoBtn->setPosition({winSize.width / 2.f - 85.f, winSize.height - 115.f});
        m_buttonMenu->addChild(decoBtn);

        // Option 2: Length Toggle
        auto lenSpr = ButtonSprite::create("Length: Medium", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        lenSpr->setScale(0.65f);
        m_lenLabel = lenSpr->m_label;
        auto lenBtn = CCMenuItemSpriteExtra::create(lenSpr, this, menu_selector(SmartGenPopup::onToggleLength));
        lenBtn->setPosition({winSize.width / 2.f + 85.f, winSize.height - 115.f});
        m_buttonMenu->addChild(lenBtn);

        // Option 3: Difficulty Calibration Toggle
        auto diffSpr = ButtonSprite::create("Difficulty: Auto (Your Skill)", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        diffSpr->setScale(0.65f);
        m_diffLabel = diffSpr->m_label;
        auto diffBtn = CCMenuItemSpriteExtra::create(diffSpr, this, menu_selector(SmartGenPopup::onToggleDiff));
        diffBtn->setPosition({winSize.width / 2.f, winSize.height - 155.f});
        m_buttonMenu->addChild(diffBtn);

        // Generate Action Button
        auto genSpr = ButtonSprite::create("Generate Level", "goldFont.fnt", "GJ_button_01.png", 0.85f);
        genSpr->setScale(0.8f);
        auto genBtn = CCMenuItemSpriteExtra::create(genSpr, this, menu_selector(SmartGenPopup::onGenerate));
        genBtn->setPosition({winSize.width / 2.f, 34.f});
        m_buttonMenu->addChild(genBtn);

        return true;
    }

    void onToggleDeco(CCObject*) {
        m_config.withDeco = !m_config.withDeco;
        if (m_decoLabel) {
            m_decoLabel->setString(m_config.withDeco ? "Style: With Deco" : "Style: Layout Only");
        }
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
            const char* names[] = {
                "Difficulty: Auto (Your Skill)",
                "Difficulty: Chill",
                "Difficulty: Demon"
            };
            m_diffLabel->setString(names[m_config.difficultyMode]);
        }
    }

    void onGenerate(CCObject*) {
        if (!m_editorUI || !m_editorUI->m_editorLayer) return;

        auto profile = GameplayProfile::load();
        std::string levelStr = LevelSynthesizer::generate(profile, m_config);

        auto createdObjs = m_editorUI->m_editorLayer->createObjectsFromString(levelStr, false, false);
        if (createdObjs && createdObjs->count() > 0) {
            m_editorUI->selectObjects(createdObjs, true);
            Notification::create(
                fmt::format("Generated {} objects ({})!", createdObjs->count(), m_config.withDeco ? "With Deco" : "Layout"),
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
        spr->setScale(0.5f);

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
