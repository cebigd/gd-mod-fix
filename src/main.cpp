#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/CCMouseDispatcher.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <algorithm>
#include <cmath>
#include <deque>
#include <string>

using namespace geode::prelude;

namespace {

struct TrailSample {
    CCPoint pos;
    CCRect hitbox;
    float rotation;
};

struct DeathCamState {
    bool isDead = false;
    bool isInspecting = false;
    bool allowReset = false;
    bool isDragging = false;
    bool showHitboxes = true;

    float targetZoom = 1.0f;
    float currentZoom = 1.0f;
    float savedScale = 1.0f;
    CCPoint savedPos = ccp(0.f, 0.f);
    CCPoint camOffset = ccp(0.f, 0.f);
    CCPoint targetOffset = ccp(0.f, 0.f);
    CCPoint lastDragPos = ccp(0.f, 0.f);

    CCPoint deathPos = ccp(0.f, 0.f);
    float deathPercent = 0.f;
    CCRect playerDeathRect = CCRectZero;
    CCRect killerRect = CCRectZero;
    bool hasKillerRect = false;

    bool keyW = false;
    bool keyA = false;
    bool keyS = false;
    bool keyD = false;

    std::deque<TrailSample> trail;
    CCDrawNode* drawNode = nullptr;
    CCLabelBMFont* hudLabel = nullptr;
    CCNode* dragLayer = nullptr;
    PlayLayer* activePlayLayer = nullptr;

    void clearKeys() {
        keyW = keyA = keyS = keyD = false;
    }

    void resetAll() {
        isDead = false;
        isInspecting = false;
        allowReset = false;
        isDragging = false;
        hasKillerRect = false;
        targetZoom = 1.0f;
        currentZoom = 1.0f;
        camOffset = ccp(0.f, 0.f);
        targetOffset = ccp(0.f, 0.f);
        trail.clear();
        clearKeys();
        if (drawNode) {
            drawNode->clear();
        }
        if (hudLabel) {
            hudLabel->setVisible(false);
        }
    }
};

DeathCamState& state() {
    static DeathCamState s;
    return s;
}

float getMinZoom() {
    return static_cast<float>(Mod::get()->getSettingValue<double>("min-zoom"));
}

float getMaxZoom() {
    return static_cast<float>(Mod::get()->getSettingValue<double>("max-zoom"));
}

float getZoomStep() {
    return static_cast<float>(Mod::get()->getSettingValue<double>("zoom-step"));
}

float getPanSpeed() {
    return static_cast<float>(Mod::get()->getSettingValue<double>("pan-speed"));
}

bool settingEnabled(char const* key) {
    return Mod::get()->getSettingValue<bool>(key);
}

void enterInspectMode(PlayLayer* pl) {
    auto& st = state();
    if (!pl || !pl->m_objectLayer || st.isInspecting) return;

    st.isInspecting = true;
    st.savedScale = pl->m_objectLayer->getScale();
    st.savedPos = pl->m_objectLayer->getPosition();
    st.currentZoom = 1.0f;
    st.targetZoom = 1.0f;
    st.camOffset = ccp(0.f, 0.f);
    st.targetOffset = ccp(0.f, 0.f);

    if (st.hudLabel) {
        st.hudLabel->setVisible(true);
    }
}

void applyZoomAtPoint(CCPoint screenPos, float scrollDeltaY) {
    auto& st = state();
    auto* pl = st.activePlayLayer;
    if (!pl || !pl->m_objectLayer || !st.isDead) return;
    if (!settingEnabled("enabled")) return;

    if (!st.isInspecting) {
        enterInspectMode(pl);
    }

    float step = getZoomStep();
    float factor = (scrollDeltaY > 0.f) ? (1.0f + step) : (1.0f / (1.0f + step));
    float prevTarget = st.targetZoom;
    float nextTarget = std::clamp(prevTarget * factor, getMinZoom(), getMaxZoom());
    if (std::abs(nextTarget - prevTarget) < 0.0001f) return;

    if (settingEnabled("zoom-to-cursor")) {
        // Mantiene fermo il punto del livello sotto il cursore del mouse
        float prevScale = st.savedScale * prevTarget;
        float nextScale = st.savedScale * nextTarget;
        float wx = (screenPos.x - (st.savedPos.x + st.targetOffset.x)) / prevScale;
        float wy = (screenPos.y - (st.savedPos.y + st.targetOffset.y)) / prevScale;
        st.targetOffset = ccp(
            (screenPos.x - wx * nextScale) - st.savedPos.x,
            (screenPos.y - wy * nextScale) - st.savedPos.y
        );
    }

    st.targetZoom = nextTarget;
}

void centerOnDeath() {
    auto& st = state();
    auto* pl = st.activePlayLayer;
    if (!pl || !pl->m_objectLayer || !st.isInspecting) return;

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    CCPoint screenCenter = ccp(winSize.width * 0.5f, winSize.height * 0.5f);
    CCPoint desiredPos = screenCenter - st.deathPos * (st.savedScale * st.targetZoom);
    st.targetOffset = desiredPos - st.savedPos;
}

void triggerRespawn() {
    auto& st = state();
    auto* pl = st.activePlayLayer;
    if (!pl) return;

    if (st.isInspecting && pl->m_objectLayer) {
        pl->m_objectLayer->setScale(st.savedScale);
        pl->m_objectLayer->setPosition(st.savedPos);
    }

    st.allowReset = true;
    pl->resetLevel();
}

void drawRectBox(CCDrawNode* node, CCRect const& rect, ccColor4F fill, ccColor4F stroke, float lineWidth) {
    CCPoint verts[4] = {
        ccp(rect.getMinX(), rect.getMinY()),
        ccp(rect.getMaxX(), rect.getMinY()),
        ccp(rect.getMaxX(), rect.getMaxY()),
        ccp(rect.getMinX(), rect.getMaxY()),
    };
    node->drawPolygon(verts, 4, fill, lineWidth, stroke);
}

void redrawDeathOverlay(PlayLayer* pl) {
    auto& st = state();
    if (!st.drawNode || !st.isDead) return;

    st.drawNode->clear();

    // 1. Scia della traiettoria prima della morte
    if (settingEnabled("show-trail") && st.trail.size() > 1) {
        for (size_t i = 1; i < st.trail.size(); ++i) {
            float alpha = static_cast<float>(i) / static_cast<float>(st.trail.size());
            st.drawNode->drawSegment(
                st.trail[i - 1].pos,
                st.trail[i].pos,
                1.4f,
                ccc4f(0.96f, 0.72f, 0.0f, 0.15f + 0.65f * alpha)
            );
        }
        // Ghost cubi ogni 6 frame
        for (size_t i = 0; i < st.trail.size(); i += 6) {
            float alpha = static_cast<float>(i + 1) / static_cast<float>(st.trail.size());
            drawRectBox(
                st.drawNode,
                st.trail[i].hitbox,
                ccc4f(0.96f, 0.72f, 0.0f, 0.04f * alpha),
                ccc4f(0.96f, 0.72f, 0.0f, 0.25f * alpha),
                0.7f
            );
        }
    }

    // 2. Hitbox oggetti vicini alla camera quando attiva
    if (st.showHitboxes && pl->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj || !obj->isVisible()) continue;
            if (ccpDistance(obj->getPosition(), st.deathPos) > 900.f) continue;

            auto rect = obj->getObjectRect();
            if (rect.size.width <= 0.f || rect.size.height <= 0.f) continue;

            if (obj->m_objectType == GameObjectType::Hazard ||
                obj->m_objectType == GameObjectType::AnimatedHazard) {
                drawRectBox(
                    st.drawNode,
                    rect,
                    ccc4f(0.94f, 0.27f, 0.27f, 0.16f),
                    ccc4f(0.94f, 0.27f, 0.27f, 0.90f),
                    0.9f
                );
            } else if (obj->m_objectType == GameObjectType::Solid) {
                drawRectBox(
                    st.drawNode,
                    rect,
                    ccc4f(0.13f, 0.77f, 0.37f, 0.08f),
                    ccc4f(0.13f, 0.77f, 0.37f, 0.55f),
                    0.7f
                );
            }
        }
    }

    // 3. Evidenziazione dell'ostacolo che ha causato la morte
    if (settingEnabled("show-killer") && st.hasKillerRect) {
        drawRectBox(
            st.drawNode,
            st.killerRect,
            ccc4f(1.0f, 0.15f, 0.20f, 0.28f),
            ccc4f(1.0f, 0.85f, 0.20f, 1.0f),
            1.6f
        );
    }

    // 4. Hitbox finale del giocatore e croce sul punto esatto di morte
    drawRectBox(
        st.drawNode,
        st.playerDeathRect,
        ccc4f(0.22f, 0.74f, 0.97f, 0.20f),
        ccc4f(0.22f, 0.74f, 0.97f, 0.95f),
        1.1f
    );
    st.drawNode->drawDot(st.deathPos, 3.5f, ccc4f(1.0f, 0.22f, 0.22f, 1.0f));
}

// Overlay invisibile per catturare click e trascinamento del mouse solo da morti
class DeathCamDragLayer : public CCLayer {
public:
    static DeathCamDragLayer* create() {
        auto* ret = new DeathCamDragLayer();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init() override {
        if (!CCLayer::init()) return false;
        this->setTouchEnabled(true);
        return true;
    }

    void registerWithTouchDispatcher() override {
        CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -500, true);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* /*event*/) override {
        auto& st = state();
        if (!st.isDead || !settingEnabled("enabled")) return false;
        if (!st.activePlayLayer || !st.activePlayLayer->m_player1 || !st.activePlayLayer->m_player1->m_isDead) return false;
        enterInspectMode(st.activePlayLayer);
        st.isDragging = true;
        st.lastDragPos = touch->getLocation();
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* /*event*/) override {
        auto& st = state();
        if (!st.isDragging || !st.isInspecting) return;
        CCPoint current = touch->getLocation();
        CCPoint delta = current - st.lastDragPos;
        st.lastDragPos = current;
        st.targetOffset = st.targetOffset + delta;
        st.camOffset = st.targetOffset;
    }

    void ccTouchEnded(CCTouch* /*touch*/, CCEvent* /*event*/) override {
        state().isDragging = false;
    }

    void ccTouchCancelled(CCTouch* /*touch*/, CCEvent* /*event*/) override {
        state().isDragging = false;
    }
};

} // namespace

// Hook principale su PlayLayer
class $modify(DeathCamPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) {
            return false;
        }

        auto& st = state();
        st.resetAll();
        st.activePlayLayer = this;
        st.showHitboxes = settingEnabled("show-hitboxes");

        // Nodo per disegnare hitbox e scia direttamente nello spazio del livello
        if (m_objectLayer) {
            auto* draw = CCDrawNode::create();
            draw->setZOrder(9999);
            m_objectLayer->addChild(draw);
            st.drawNode = draw;
        }

        // Layer per drag con il mouse
        auto* drag = DeathCamDragLayer::create();
        drag->setZOrder(900);
        this->addChild(drag);
        st.dragLayer = drag;

        // Etichetta informativa discreta visibile solo durante l'ispezione
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto* label = CCLabelBMFont::create("", "chatFont.fnt");
        label->setPosition(ccp(winSize.width * 0.5f, 22.f));
        label->setScale(0.75f);
        label->setZOrder(1000);
        label->setVisible(false);
        this->addChild(label);
        st.hudLabel = label;

        return true;
    }

    void onQuit() {
        auto& st = state();
        st.resetAll();
        st.activePlayLayer = nullptr;
        st.drawNode = nullptr;
        st.hudLabel = nullptr;
        st.dragLayer = nullptr;
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        auto& st = state();
        if (!settingEnabled("enabled") || !player || player != m_player1) {
            PlayLayer::destroyPlayer(player, object);
            return;
        }

        // Ignora il check anti-cheat interno di Geometry Dash chiamato all'avvio del livello!
        if (object == m_anticheatSpike) {
            PlayLayer::destroyPlayer(player, object);
            return;
        }

        bool wasPlayerDead = player->m_isDead;
        bool wasOurDead = st.isDead;

        PlayLayer::destroyPlayer(player, object);

        // Entra in DeathCam solo se il giocatore è davvero morto
        if (wasPlayerDead || !player->m_isDead || wasOurDead) return;

        // Salva il fotogramma esatto della morte
        st.isDead = true;
        st.allowReset = false;
        st.deathPos = player->getPosition();
        st.deathPercent = this->getCurrentPercent();
        st.playerDeathRect = player->getObjectRect();
        st.showHitboxes = settingEnabled("show-hitboxes");

        if (object) {
            st.killerRect = object->getObjectRect();
            st.hasKillerRect = (st.killerRect.size.width > 0.f && st.killerRect.size.height > 0.f);
        } else {
            st.hasKillerRect = false;
        }

        if (settingEnabled("auto-pause-on-death")) {
            enterInspectMode(this);
        }

        redrawDeathOverlay(this);
    }

    void resetLevel() {
        auto& st = state();
        if (st.isInspecting && !st.allowReset && m_player1 && m_player1->m_isDead) {
            // Blocca il respawn automatico mentre sei morto e stai zoomando/esplorando
            return;
        }

        if (m_objectLayer && st.isInspecting) {
            m_objectLayer->setScale(st.savedScale);
            m_objectLayer->setPosition(st.savedPos);
        }

        st.resetAll();
        PlayLayer::resetLevel();
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        auto& st = state();
        if (!settingEnabled("enabled")) return;

        // Sicurezza: se il livello è stato riavviato e il giocatore è vivo, ripristina subito camera e gameplay
        if (st.isDead && m_player1 && !m_player1->m_isDead) {
            if (st.isInspecting && m_objectLayer) {
                m_objectLayer->setScale(st.savedScale);
                m_objectLayer->setPosition(st.savedPos);
            }
            st.resetAll();
        }

        if (!st.isDead && m_player1) {
            st.trail.push_back(TrailSample{
                m_player1->getPosition(),
                m_player1->getObjectRect(),
                m_player1->getRotation()
            });
            while (st.trail.size() > 90) {
                st.trail.pop_front();
            }
            return;
        }

        if (st.isInspecting && m_objectLayer) {
            
            // Movimento libero da tastiera (WASD / Frecce)
            float pan = getPanSpeed() * dt;
            if (st.keyA) st.targetOffset.x += pan;
            if (st.keyD) st.targetOffset.x -= pan;
            if (st.keyW) st.targetOffset.y -= pan;
            if (st.keyS) st.targetOffset.y += pan;
            

            // Interpolazione fluida dello zoom e della posizione
            float blend = std::min(1.0f, dt * 16.0f);
            st.currentZoom += (st.targetZoom - st.currentZoom) * blend;
            st.camOffset.x += (st.targetOffset.x - st.camOffset.x) * blend;
            st.camOffset.y += (st.targetOffset.y - st.camOffset.y) * blend;

            m_objectLayer->setScale(st.savedScale * st.currentZoom);
            m_objectLayer->setPosition(ccp(st.savedPos.x + st.camOffset.x, st.savedPos.y + st.camOffset.y));

            if (st.hudLabel) {
                auto text = fmt::format(
                    "Morte {:.1f}%  |  Zoom {:.2f}x  |  Scroll: Zoom  Trascina: Muovi  H: Hitbox  C: Centra  R: Respawn",
                    st.deathPercent,
                    st.currentZoom
                );
                st.hudLabel->setString(text.c_str());
                st.hudLabel->setVisible(true);
            }
        }
    }
};

#ifdef GEODE_IS_DESKTOP
// Intercetta la rotellina del mouse su Windows e macOS durante PlayLayer
class $modify(DeathCamMouse, CCMouseDispatcher) {
    bool dispatchScrollMSG(float y, float x) {
        auto& st = state();
        if (st.activePlayLayer && st.isDead && st.activePlayLayer->m_player1 && st.activePlayLayer->m_player1->m_isDead && settingEnabled("enabled")) {
            auto mousePos = cocos::getMousePos();
            applyZoomAtPoint(mousePos, y);
            return true;
        }
        return CCMouseDispatcher::dispatchScrollMSG(y, x);
    }
};
#endif

// Scorciatoie tastiera in modalità ispezione morte
class $modify(DeathCamKeyboard, CCKeyboardDispatcher) {
    bool dispatchKeyboardMSG(enumKeyCodes key, bool down, bool repeat, double timestamp) {
        auto& st = state();
        if (st.activePlayLayer && st.isDead && st.activePlayLayer->m_player1 && st.activePlayLayer->m_player1->m_isDead && settingEnabled("enabled")) {
            if (key == KEY_W || key == KEY_Up) st.keyW = down;
            if (key == KEY_A || key == KEY_Left) st.keyA = down;
            if (key == KEY_S || key == KEY_Down) st.keyS = down;
            if (key == KEY_D || key == KEY_Right) st.keyD = down;

            if (down && !repeat) {
                if (key == KEY_R || key == KEY_Enter) {
                    triggerRespawn();
                    return true;
                }
                if (key == KEY_H) {
                    st.showHitboxes = !st.showHitboxes;
                    redrawDeathOverlay(st.activePlayLayer);
                    return true;
                }
                if (key == KEY_C) {
                    centerOnDeath();
                    return true;
                }
            }
        }
        return CCKeyboardDispatcher::dispatchKeyboardMSG(key, down, repeat, timestamp);
    }
};
