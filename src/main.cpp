#include <Geode/Geode.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <algorithm>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// Action tags
// ---------------------------------------------------------------------------
static constexpr int WOBBLE_TAG        = 2626;
static constexpr int PLAYER_WOBBLE_TAG = 2627;
static constexpr int FALL_TAG          = 2628;

// ---------------------------------------------------------------------------
// Original-state snapshot — taken once per object on first modification.
// Restored on resetLevel / onQuit so the level is clean for the next attempt.
// ---------------------------------------------------------------------------
struct OriginalState {
    CCPoint pos;
    float   rot;
    float   sx, sy;
    GLubyte opacity;
};
static std::unordered_map<CCNode*, OriginalState> g_originalStates;

// Objects that have begun falling in physics mode — skip re-triggering
static std::unordered_set<CCNode*> g_fallenObjects;

// Last object touched by each player — for death wobble on reset
static GameObject* g_lastTouched1 = nullptr;
static GameObject* g_lastTouched2 = nullptr;

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
static bool isEnabled() {
    return Mod::get()->getSettingValue<bool>("enabled");
}
static bool isPhysicsMode() {
    return Mod::get()->getSettingValue<bool>("physics-mode");
}

// ---------------------------------------------------------------------------
// Snapshot / restore
// ---------------------------------------------------------------------------
static void snapshotState(CCNode* node) {
    if (!node || g_originalStates.count(node)) return;
    // All snapshotted nodes are GameObject* which inherits CCSprite
    auto* spr = static_cast<CCSprite*>(node);
    g_originalStates[node] = {
        node->getPosition(),
        node->getRotation(),
        node->getScaleX(),
        node->getScaleY(),
        spr->getOpacity()
    };
}

static void restoreAllObjects() {
    for (auto& [node, st] : g_originalStates) {
        node->stopActionByTag(WOBBLE_TAG);
        node->stopActionByTag(FALL_TAG);
        node->setPosition(st.pos);
        node->setRotation(st.rot);
        node->setScaleX(st.sx);
        node->setScaleY(st.sy);
        static_cast<CCSprite*>(node)->setOpacity(st.opacity);
        node->setVisible(true);
    }
    g_originalStates.clear();
    g_fallenObjects.clear();
}

// ---------------------------------------------------------------------------
// Core wobble for a single node with optional stagger delay.
//
// Rotation (net = 0):  +1 -1.6 +1.2 -0.85 +0.55 -0.3  =  0.0
// Scale pulse uses CCScaleBy so it works with any base scale.
//
// physics-mode: wobble is followed by a dramatic gravity fall + tumble + fade.
// ---------------------------------------------------------------------------
static void applyWobbleSingle(CCNode* node, float intensity, float delay = 0.0f) {
    if (!node) return;
    if (!isEnabled()) return;
    if (isPhysicsMode() && g_fallenObjects.count(node)) return;
    if (!isPhysicsMode() && node->getActionByTag(WOBBLE_TAG)) return;

    snapshotState(node);

    float i = intensity;

    auto* rot = CCSequence::create(
        CCEaseSineOut::create(CCRotateBy::create(0.06f,  i)),
        CCEaseSineOut::create(CCRotateBy::create(0.10f, -i * 1.6f)),
        CCEaseSineOut::create(CCRotateBy::create(0.09f,  i * 1.2f)),
        CCEaseSineOut::create(CCRotateBy::create(0.09f, -i * 0.85f)),
        CCEaseSineOut::create(CCRotateBy::create(0.09f,  i * 0.55f)),
        CCEaseSineOut::create(CCRotateBy::create(0.08f, -i * 0.3f)),
        nullptr
    );

    // CCScaleBy works relative to any base scale
    auto* scl = CCSequence::create(
        CCEaseBackOut::create(CCScaleBy::create(0.06f, 1.08f)),
        CCEaseSineOut::create(CCScaleBy::create(0.45f, 1.0f / 1.08f)),
        nullptr
    );

    CCActionInterval* wobble = CCSpawn::create(rot, scl, nullptr);

    if (isPhysicsMode()) {
        g_fallenObjects.insert(node);

        // Dramatic gravity fall: accelerating drop + fast tumble + immediate fade
        auto* fall = CCSpawn::create(
            CCEaseIn::create(CCMoveBy::create(1.5f, CCPoint(0.f, -900.f)), 2.5f),
            CCRepeat::create(CCRotateBy::create(0.15f, 120.f), 10),
            CCFadeOut::create(1.0f),
            nullptr
        );
        fall->setTag(FALL_TAG);
        wobble = CCSequence::create(wobble, fall, nullptr);
    }

    CCActionInterval* action = (delay > 0.001f)
        ? CCSequence::create(CCDelayTime::create(delay), wobble, nullptr)
        : wobble;

    action->setTag(WOBBLE_TAG);
    node->runAction(action);
}

// ---------------------------------------------------------------------------
// Structure bending — collects connected objects then wave-propagates wobble.
//
// Detection order:
//   1. Editor groups (objects sharing any group ID with the touched object)
//   2. Spatial proximity fallback (objects within 80 px, max 60 results)
//
// Wave effect: each object gets a stagger delay proportional to its distance
// from the contact point, and taller objects sway with higher amplitude.
// ---------------------------------------------------------------------------
static void applyStructureWobble(PlayLayer* layer, GameObject* touched) {
    if (!layer || !touched) return;

    CCPoint contactPos = touched->getPosition();

    // (object, delay)
    std::vector<std::pair<GameObject*, float>> queue;
    std::unordered_set<GameObject*> seen;
    seen.insert(touched);
    queue.push_back({touched, 0.0f});

    bool hasGroups = (touched->m_groupCount > 0) && (touched->m_groups != nullptr);

    if (hasGroups) {
        for (int gi = 0; gi < (int)touched->m_groupCount; gi++) {
            short gid = (*touched->m_groups)[gi];
            if (gid <= 0 || (size_t)gid >= layer->m_groups.size()) continue;
            CCArray* arr = layer->m_groups[(size_t)gid];
            if (!arr) continue;
            for (int j = 0; j < (int)arr->count(); j++) {
                auto* obj = typeinfo_cast<GameObject*>(arr->objectAtIndex(j));
                if (!obj || seen.count(obj)) continue;
                seen.insert(obj);
                float dist = ccpDistance(obj->getPosition(), contactPos);
                queue.push_back({obj, dist / 500.0f});
            }
        }
    } else {
        // Proximity fallback — search all objects, cap results at 60
        if (layer->m_objects) {
            int total = (int)layer->m_objects->count();
            for (int j = 0; j < total && (int)queue.size() <= 60; j++) {
                auto* obj = typeinfo_cast<GameObject*>(layer->m_objects->objectAtIndex(j));
                if (!obj || seen.count(obj)) continue;
                float dist = ccpDistance(obj->getPosition(), contactPos);
                if (dist <= 80.0f) {
                    seen.insert(obj);
                    queue.push_back({obj, dist / 500.0f});
                }
            }
        }
    }

    // Wave: higher objects sway more (tower-bending effect)
    for (auto& [obj, delay] : queue) {
        float heightAbove   = obj->getPositionY() - contactPos.y;
        float intensityMult = 1.0f + std::max(0.0f, heightAbove * 0.02f);
        applyWobbleSingle(obj, 12.0f * intensityMult, delay);
    }
}

// ---------------------------------------------------------------------------
// Player wobble — CCSkewTo avoids fighting GD's per-frame rotation writes.
// Net skew = 0:  +15 -10.5 +7 -4 +2 → 0
// ---------------------------------------------------------------------------
static void applyPlayerWobble(CCNode* node) {
    if (!node) return;
    if (!isEnabled()) return;
    if (node->getActionByTag(PLAYER_WOBBLE_TAG)) return;

    auto* seq = CCSequence::create(
        CCEaseSineOut::create(CCSkewTo::create(0.06f,  15.0f, 0.0f)),
        CCEaseSineOut::create(CCSkewTo::create(0.10f, -10.5f, 0.0f)),
        CCEaseSineOut::create(CCSkewTo::create(0.09f,   7.0f, 0.0f)),
        CCEaseSineOut::create(CCSkewTo::create(0.09f,  -4.0f, 0.0f)),
        CCEaseSineOut::create(CCSkewTo::create(0.09f,   2.0f, 0.0f)),
        CCEaseSineOut::create(CCSkewTo::create(0.08f,   0.0f, 0.0f)),
        nullptr
    );
    seq->setTag(PLAYER_WOBBLE_TAG);
    node->runAction(seq);
}

static void cleanPlayerWobble(PlayerObject* p) {
    if (!p) return;
    p->stopActionByTag(PLAYER_WOBBLE_TAG);
    p->setSkewX(0.f);
    p->setSkewY(0.f);
}

// ---------------------------------------------------------------------------
// Hook: PlayerObject::collidedWithObject
// ---------------------------------------------------------------------------
class $modify(WobblePlayer, PlayerObject) {
    bool collidedWithObject(float p0, GameObject* p1, cocos2d::CCRect p2, bool p3) {
        bool result = PlayerObject::collidedWithObject(p0, p1, p2, p3);

        if (isEnabled()) {
            auto* pl = PlayLayer::get();
            if (pl) {
                if (this == pl->m_player1) g_lastTouched1 = p1;
                else                       g_lastTouched2 = p1;
                applyStructureWobble(pl, p1);
            }
            applyPlayerWobble(this);
        }

        return result;
    }
};

// ---------------------------------------------------------------------------
// Hook: PlayLayer
//   resetLevel — restores all moved/faded objects, applies death wobble,
//                cleans player skew.
//   onQuit     — same cleanup when leaving the level.
// ---------------------------------------------------------------------------
class $modify(WobbleLayer, PlayLayer) {
    void resetLevel() {
        // Restore every modified object BEFORE GD resets the level.
        // This stops in-progress fall actions and resets pos/rot/scale/opacity.
        restoreAllObjects();

        if (isEnabled()) {
            // Death wobble: one big hit on the killing object
            if (g_lastTouched1) {
                snapshotState(g_lastTouched1);
                applyWobbleSingle(g_lastTouched1, 22.0f);
            }
            if (g_lastTouched2) {
                snapshotState(g_lastTouched2);
                applyWobbleSingle(g_lastTouched2, 22.0f);
            }

            cleanPlayerWobble(m_player1);
            cleanPlayerWobble(m_player2);
        }

        g_lastTouched1 = nullptr;
        g_lastTouched2 = nullptr;

        PlayLayer::resetLevel();
    }

    void onQuit() {
        restoreAllObjects();
        cleanPlayerWobble(m_player1);
        cleanPlayerWobble(m_player2);
        g_lastTouched1 = nullptr;
        g_lastTouched2 = nullptr;
        PlayLayer::onQuit();
    }
};
