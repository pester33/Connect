#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/random.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Popup.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "server.hpp"

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

using Reply = std::function<void(matjson::Value)>;

static matjson::Value ok(matjson::Value data = matjson::Value()) {
    auto out = matjson::makeObject({ { "ok", true } });
    if (!data.isNull()) out.set("data", std::move(data));
    return out;
}

static matjson::Value fail(std::string const& msg) {
    return matjson::makeObject({ { "ok", false }, { "error", msg } });
}

static std::string str(matjson::Value const& v, char const* key, std::string def = "") {
    return v[key].asString().unwrapOr(def);
}
static double num(matjson::Value const& v, char const* key, double def = 0.0) {
    return v[key].asDouble().unwrapOr(def);
}
static bool has(matjson::Value const& v, char const* key) {
    return v.contains(key) && !v[key].isNull();
}
static bool flag(matjson::Value const& v, char const* key, bool def = false) {
    return v[key].asBool().unwrapOr(def);
}

// "1,8,2,15,3,15" -> ordered key/value pairs (GD's object save format)
using Props = std::vector<std::pair<std::string, std::string>>;

static Props parseProps(std::string const& s) {
    Props out;
    auto parts = utils::string::split(s, ",");
    for (size_t i = 0; i + 1 < parts.size(); i += 2) out.push_back({ parts[i], parts[i + 1] });
    return out;
}

static std::string joinProps(Props const& props) {
    std::string out;
    for (auto& [k, v] : props) {
        if (!out.empty()) out += ",";
        out += k + "," + v;
    }
    return out;
}

static std::string getProp(Props const& props, std::string const& key) {
    for (auto& [k, v] : props) if (k == key) return v;
    return "";
}

static void setProp(Props& props, std::string const& key, std::string const& value) {
    for (auto& [k, v] : props) {
        if (k == key) { v = value; return; }
    }
    props.push_back({ key, value });
}

static void removeProp(Props& props, std::string const& key) {
    std::erase_if(props, [&](auto const& kv) { return kv.first == key; });
}

static std::string fmtNum(double d) {
    if (d == static_cast<long long>(d)) return std::to_string(static_cast<long long>(d));
    return fmt::format("{}", d);
}

static std::string objectString(GameObject* obj, LevelEditorLayer* editor) {
    return std::string(obj->getSaveString(editor));
}

// The editor draws objects 90 units higher than their saved position (the ground sits at y = 90 on
// screen). Everything Claude sees and sends uses the saved ("level") coordinates: ground top y = 0,
// first block row centered at y = 15.
static constexpr float EDITOR_Y_OFFSET = 90.f;

static CCPoint levelPos(GameObject* obj) {
    auto p = obj->getPosition();
    return { p.x, p.y - EDITOR_Y_OFFSET };
}

static matjson::Value describeObject(GameObject* obj, LevelEditorLayer* editor, bool full) {
    auto saved = objectString(obj, editor);
    auto props = parseProps(saved);
    auto pos = levelPos(obj);
    if (auto sx = utils::numFromString<float>(getProp(props, "2"))) pos.x = sx.unwrap();
    if (auto sy = utils::numFromString<float>(getProp(props, "3"))) pos.y = sy.unwrap();
    auto out = matjson::makeObject({
        { "uid", obj->m_uniqueID },
        { "id", obj->m_objectID },
        { "x", pos.x },
        { "y", pos.y },
        { "rotation", obj->getRotation() },
        { "scale_x", obj->getScaleX() },
        { "scale_y", obj->getScaleY() },
    });
    auto groups = getProp(props, "57");
    if (!groups.empty()) {
        std::vector<matjson::Value> list;
        for (auto& g : utils::string::split(groups, ".")) list.push_back(utils::numFromString<int>(g).unwrapOr(0));
        out.set("groups", matjson::Value(list));
    }
    auto main = getProp(props, "21");
    if (!main.empty()) out.set("main_color", utils::numFromString<int>(main).unwrapOr(0));
    auto detail = getProp(props, "22");
    if (!detail.empty()) out.set("detail_color", utils::numFromString<int>(detail).unwrapOr(0));
    if (full) out.set("data", saved);
    return out;
}

// Applies the friendly fields (x, y, rotation...) to an object save string
static void applyFields(Props& props, matjson::Value const& o) {
    if (has(o, "id")) setProp(props, "1", fmtNum(num(o, "id")));
    if (has(o, "x")) setProp(props, "2", fmtNum(num(o, "x")));
    if (has(o, "y")) setProp(props, "3", fmtNum(num(o, "y")));
    if (has(o, "dx")) setProp(props, "2", fmtNum(utils::numFromString<double>(getProp(props, "2")).unwrapOr(0) + num(o, "dx")));
    if (has(o, "dy")) setProp(props, "3", fmtNum(utils::numFromString<double>(getProp(props, "3")).unwrapOr(0) + num(o, "dy")));
    if (has(o, "rotation")) setProp(props, "6", fmtNum(num(o, "rotation")));
    if (has(o, "scale")) {
        auto sc = fmtNum(num(o, "scale", 1));
        setProp(props, "32", sc);
        removeProp(props, "128");
        removeProp(props, "129");
    }
    if (has(o, "scale_x")) setProp(props, "128", fmtNum(num(o, "scale_x", 1)));
    if (has(o, "scale_y")) setProp(props, "129", fmtNum(num(o, "scale_y", 1)));
    if (has(o, "flip_x")) setProp(props, "4", flag(o, "flip_x") ? "1" : "0");
    if (has(o, "flip_y")) setProp(props, "5", flag(o, "flip_y") ? "1" : "0");
    if (has(o, "main_color")) setProp(props, "21", fmtNum(num(o, "main_color")));
    if (has(o, "detail_color")) setProp(props, "22", fmtNum(num(o, "detail_color")));
    if (has(o, "editor_layer")) setProp(props, "20", fmtNum(num(o, "editor_layer")));
    if (has(o, "z_order")) setProp(props, "25", fmtNum(num(o, "z_order")));
    if (o["groups"].isArray()) {
        std::string g;
        for (auto& id : o["groups"]) {
            if (!g.empty()) g += ".";
            g += fmtNum(id.asDouble().unwrapOr(0));
        }
        if (g.empty()) removeProp(props, "57");
        else setProp(props, "57", g);
    }
    // add / remove single groups without touching the others
    if (o["add_groups"].isArray() || o["remove_groups"].isArray()) {
        std::vector<std::string> list;
        auto cur = getProp(props, "57");
        if (!cur.empty()) list = utils::string::split(cur, ".");
        if (o["add_groups"].isArray()) {
            for (auto& id : o["add_groups"]) {
                auto s = fmtNum(id.asDouble().unwrapOr(0));
                if (s != "0" && std::find(list.begin(), list.end(), s) == list.end()) list.push_back(s);
            }
        }
        if (o["remove_groups"].isArray()) {
            for (auto& id : o["remove_groups"]) {
                auto s = fmtNum(id.asDouble().unwrapOr(0));
                std::erase(list, s);
            }
        }
        if (list.size() > 10) list.resize(10); // GD keeps at most 10 groups per object
        if (list.empty()) removeProp(props, "57");
        else setProp(props, "57", utils::string::join(list, "."));
    }
    // anything else, in GD's own key/value form: "extra": {"10": "0.5", ...}
    if (o["extra"].isObject()) {
        for (auto& [k, v] : o["extra"]) {
            setProp(props, k, v.isString() ? v.asString().unwrapOr("") : v.dump(matjson::NO_INDENTATION));
        }
    }
}

static LevelEditorLayer* needEditor(Reply const& reply) {
    auto ed = LevelEditorLayer::get();
    if (!ed) reply(fail("The level editor isn't open. Open a level with my_level_open (mode \"edit\") first."));
    return ed;
}

static std::unordered_map<int, GameObject*> objectsByUid(LevelEditorLayer* ed) {
    std::unordered_map<int, GameObject*> out;
    if (ed->m_objects) for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) out[obj->m_uniqueID] = obj;
    return out;
}

static std::vector<matjson::Value> uidsOf(CCArray* objects) {
    std::vector<matjson::Value> out;
    if (objects) for (auto obj : CCArrayExt<GameObject*>(objects)) out.push_back(obj->m_uniqueID);
    return out;
}

static void removeObjects(LevelEditorLayer* ed, std::vector<GameObject*> const& objs, bool undoable) {
    for (auto obj : objs) {
        Ref<GameObject> hold = obj;
        if (obj->m_isSelected && ed->m_editorUI) ed->m_editorUI->deselectObject(obj);
        ed->removeObject(obj, !undoable);
    }
}

static std::vector<int> groupsOf(GameObject* obj, LevelEditorLayer* ed) {
    std::vector<int> out;
    auto g = getProp(parseProps(objectString(obj, ed)), "57");
    if (g.empty()) return out;
    for (auto& s : utils::string::split(g, ".")) {
        if (auto n = utils::numFromString<int>(s)) out.push_back(n.unwrap());
    }
    return out;
}

// ----- tiny PNG writer (no compression library needed: zlib "stored" blocks)
static uint32_t crc32Of(uint8_t const* data, size_t len, uint32_t crc = 0) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void putU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x);
}

static void pngChunk(std::vector<uint8_t>& out, char const* type, std::vector<uint8_t> const& data) {
    putU32(out, static_cast<uint32_t>(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    putU32(out, crc32Of(body.data(), body.size()));
}

// rgb: w*h*3 bytes, top row first
static std::vector<uint8_t> encodePNG(std::vector<uint8_t> const& rgb, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve((w * 3 + 1) * h);
    for (int y = 0; y < h; y++) {
        raw.push_back(0); // no filter
        raw.insert(raw.end(), rgb.begin() + y * w * 3, rgb.begin() + (y + 1) * w * 3);
    }
    std::vector<uint8_t> z = { 0x78, 0x01 };
    size_t pos = 0;
    while (pos < raw.size() || raw.empty()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(n & 0xFF); z.push_back(n >> 8);
        z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
        if (last) break;
    }
    uint32_t a = 1, b = 0;
    for (auto c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    putU32(z, (b << 16) | a);

    std::vector<uint8_t> out = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    std::vector<uint8_t> ihdr;
    putU32(ihdr, w); putU32(ihdr, h);
    ihdr.insert(ihdr.end(), { 8, 2, 0, 0, 0 }); // 8-bit RGB
    pngChunk(out, "IHDR", ihdr);
    pngChunk(out, "IDAT", z);
    pngChunk(out, "IEND", {});
    return out;
}

static std::string toBase64(std::vector<uint8_t> const& data) {
    static constexpr char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        uint32_t n = data[i] << 16;
        if (i + 1 < data.size()) n |= data[i + 1] << 8;
        if (i + 2 < data.size()) n |= data[i + 2];
        out += chars[(n >> 18) & 63];
        out += chars[(n >> 12) & 63];
        out += i + 1 < data.size() ? chars[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? chars[n & 63] : '=';
    }
    return out;
}

// Renders what GD shows (optionally without the editor buttons) into a small PNG
static std::string screenshotBase64(int maxWidth, bool hideUI, int& outW, int& outH) {
    auto director = CCDirector::sharedDirector();
    auto scene = director->getRunningScene();
    if (!scene) return "";
    auto win = director->getWinSize();
    auto rt = CCRenderTexture::create(static_cast<int>(win.width), static_cast<int>(win.height), kCCTexture2DPixelFormat_RGBA8888);
    if (!rt) return "";

    auto ed = LevelEditorLayer::get();
    auto ui = ed ? static_cast<CCNode*>(ed->m_editorUI) : nullptr;
    bool uiWasVisible = ui && ui->isVisible();
    if (hideUI && ui) ui->setVisible(false);
    CCNode* cursor = ed && ed->m_objectLayer ? ed->m_objectLayer->getChildByID("ai-cursor"_spr) : nullptr;
    bool cursorWasVisible = cursor && cursor->isVisible();
    if (cursor) cursor->setVisible(false);

    rt->beginWithClear(0, 0, 0, 1);
    scene->visit();
    rt->end();

    if (ui) ui->setVisible(uiWasVisible);
    if (cursor) cursor->setVisible(cursorWasVisible);

    auto image = rt->newCCImage(true);
    if (!image) return "";
    int iw = image->getWidth(), ih = image->getHeight();
    auto px = image->getData();
    int step = std::max(1, (iw + maxWidth - 1) / maxWidth);
    int w = iw / step, h = ih / step;
    std::vector<uint8_t> rgb;
    rgb.reserve(w * h * 3);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            auto p = px + ((y * step) * iw + x * step) * 4;
            rgb.push_back(p[0]); rgb.push_back(p[1]); rgb.push_back(p[2]);
        }
    }
    image->release();
    outW = w; outH = h;
    return toBase64(encodePNG(rgb, w, h));
}

// The level string without its header (header = settings and colors, before the first ';')
static std::string objectsPart(std::string const& level) {
    auto semi = level.find(';');
    if (semi == std::string::npos) return level;
    auto first = level.substr(0, semi);
    if (first.starts_with("kS") || first.starts_with("kA") || first.find("kS38") != std::string::npos) return level.substr(semi + 1);
    return level;
}

static GJGameLevel* findMyLevel(matjson::Value const& req) {
    auto levels = LocalLevelManager::get()->m_localLevels;
    if (!levels) return nullptr;
    if (has(req, "index")) {
        int i = static_cast<int>(num(req, "index", -1));
        if (i >= 0 && i < static_cast<int>(levels->count())) return static_cast<GJGameLevel*>(levels->objectAtIndex(i));
        return nullptr;
    }
    auto name = utils::string::toLower(str(req, "name"));
    for (auto lvl : CCArrayExt<GJGameLevel*>(levels)) {
        if (utils::string::toLower(std::string(lvl->m_levelName)) == name) return lvl;
    }
    return nullptr;
}

static void openEditor(GJGameLevel* level) {
    // go straight into the editor (pressing Edit on the level page during
    // the fade did nothing, so the level page stayed open)
    auto scene = LevelEditorLayer::scene(level, false);
    CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.4f, scene));
}

static void playLevel(GJGameLevel* level) {
#if GEODE_COMP_GD_VERSION >= 22091
    auto scene = PlayLayer::scene(level, false);
#else
    auto scene = PlayLayer::scene(level, false, false);
#endif
    CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.4f, scene));
}

static std::string screenName() {
    if (PlayLayer::get()) return "playing";
    if (LevelEditorLayer::get()) return "editor";
    auto scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return "loading";
    if (typeinfo_cast<CCTransitionScene*>(scene)) return "changing screens";
    if (scene->getChildByType<MenuLayer>(0)) return "main menu";
    if (scene->getChildByType<LevelInfoLayer>(0)) return "online level page";
    if (scene->getChildByType<EditLevelLayer>(0)) return "my level page";
    if (scene->getChildByType<LevelBrowserLayer>(0)) return "level list";
    if (scene->getChildByType<CreatorLayer>(0)) return "create menu";
    if (scene->getChildByType<LevelSelectLayer>(0)) return "main levels";
    return "other";
}

// ---------------------------------------------------------------------------
// Online levels: GD's level search, by ID
// ---------------------------------------------------------------------------

class OnlineFetcher : public CCObject, public LevelManagerDelegate {
public:
    std::function<void(GJGameLevel*)> m_done;

    void finish(CCArray* levels) {
        auto done = std::move(m_done);
        m_done = nullptr;
        if (GameLevelManager::get()->m_levelManagerDelegate == this) GameLevelManager::get()->m_levelManagerDelegate = nullptr;
        if (!done) return;
        GJGameLevel* level = nullptr;
        if (levels && levels->count() > 0) level = typeinfo_cast<GJGameLevel*>(levels->objectAtIndex(0));
        done(level);
    }
    void loadLevelsFinished(CCArray* levels, char const*) override { this->finish(levels); }
    void loadLevelsFinished(CCArray* levels, char const*, int) override { this->finish(levels); }
    void loadLevelsFailed(char const*) override { this->finish(nullptr); }
    void loadLevelsFailed(char const*, int) override { this->finish(nullptr); }
};

static OnlineFetcher* fetcher() {
    static OnlineFetcher* f = [] {
        auto f = new OnlineFetcher();
        f->retain(); // lives for the whole game
        return f;
    }();
    return f;
}

// ---------------------------------------------------------------------------
// The commands Claude can send
// ---------------------------------------------------------------------------


// ---------------------------------------------------------------------------
// The AI cursor: shows in the editor where the AI is working (toggle with the AI button)
// ---------------------------------------------------------------------------

static std::string s_aiName = "AI";

static bool aiCursorEnabled() {
    return Mod::get()->getSavedValue<bool>("show-ai-cursor", true);
}

class AICursor : public CCNode {
public:
    CCLabelBMFont* m_name = nullptr;
    CCLabelBMFont* m_action = nullptr;
    float m_idle = 0.f;

    static AICursor* create() {
        auto ret = new AICursor();
        if (ret->init()) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        auto draw = CCDrawNode::create();
        CCPoint arrow[] = { { 0, 0 }, { 0, -26 }, { 19, -19 } };
        draw->drawPolygon(arrow, 3, { 0.85f, 0.47f, 0.34f, 1.f }, 1.5f, { 1.f, 1.f, 1.f, 1.f });
        this->addChild(draw);

        m_name = CCLabelBMFont::create(s_aiName.c_str(), "bigFont.fnt");
        m_name->setAnchorPoint({ 0.f, 1.f });
        m_name->setScale(0.42f);
        m_name->setPosition({ 16.f, -24.f });
        m_name->setColor({ 255, 190, 160 });
        this->addChild(m_name);

        m_action = CCLabelBMFont::create("", "chatFont.fnt");
        m_action->setAnchorPoint({ 0.f, 1.f });
        m_action->setScale(0.55f);
        m_action->setPosition({ 16.f, -38.f });
        this->addChild(m_action);

        this->setZOrder(9999);
        this->setID("ai-cursor"_spr);
        this->schedule(schedule_selector(AICursor::tick));
        return true;
    }

    void tick(float dt) {
        // same size on screen at any zoom
        if (auto parent = this->getParent()) {
            float s = parent->getScale();
            if (s > 0.01f) this->setScale(1.f / s);
        }
        m_idle += dt;
        if (m_idle > 6.f) m_action->setString("");
        this->setVisible(aiCursorEnabled());
    }

    void show(CCPoint nodePos, std::string const& action) {
        m_name->setString(s_aiName.c_str());
        m_action->setString(action.c_str());
        m_idle = 0.f;
        this->stopAllActions();
        this->runAction(CCEaseSineInOut::create(CCMoveTo::create(0.35f, nodePos)));
    }
};

static AICursor* aiCursor(LevelEditorLayer* ed, bool create) {
    if (!ed || !ed->m_objectLayer) return nullptr;
    auto layer = ed->m_objectLayer;
    if (auto found = typeinfo_cast<AICursor*>(layer->getChildByID("ai-cursor"_spr))) return found;
    if (!create) return nullptr;
    auto c = AICursor::create();
    // start where the player is looking
    auto win = CCDirector::sharedDirector()->getWinSize();
    c->setPosition(layer->convertToNodeSpace({ win.width / 2, win.height / 2 }));
    layer->addChild(c);
    return c;
}

// point the cursor at a spot in the editor (editor node coordinates)
static void aiPoint(LevelEditorLayer* ed, CCPoint nodePos, std::string const& action) {
    if (auto c = aiCursor(ed, true)) c->show(nodePos, action);
}

// point at the middle of some objects
static void aiPointAt(LevelEditorLayer* ed, CCArray* objects, std::string const& action) {
    if (!objects || objects->count() == 0) return;
    float minX = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (auto obj : CCArrayExt<GameObject*>(objects)) {
        auto p = obj->getPosition();
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x); maxY = std::max(maxY, p.y);
    }
    aiPoint(ed, { (minX + maxX) / 2, maxY }, action);
}

static std::string plural(int n, char const* word) {
    return fmt::format("{} {}{}", n, word, n == 1 ? "" : "s");
}

static void dispatch(matjson::Value const& req, Reply reply) {
    auto cmd = str(req, "cmd");
    if (has(req, "_ai")) {
        auto name = str(req, "_ai");
        if (!name.empty()) s_aiName = name.substr(0, 24);
    }

    if (cmd == "status") {
        auto out = matjson::makeObject({ { "screen", screenName() }, { "gd_version", GEODE_COMP_GD_VERSION } });
        if (auto ed = LevelEditorLayer::get()) {
            auto win = CCDirector::sharedDirector()->getWinSize();
            auto center = ed->m_objectLayer->convertToNodeSpace(CCPoint(win.width / 2, win.height / 2));
            out.set("editor", matjson::makeObject({
                { "level", ed->m_level ? std::string(ed->m_level->m_levelName) : std::string() },
                { "objects", ed->m_objects ? static_cast<int>(ed->m_objects->count()) : 0 },
                { "playtesting", ed->m_playbackMode != PlaybackMode::Not },
                { "camera_x", center.x },
                { "camera_y", center.y },
                { "zoom", ed->m_objectLayer->getScale() },
            }));
        }
        if (auto pl = PlayLayer::get()) {
            auto play = matjson::makeObject({
                { "level", pl->m_level ? std::string(pl->m_level->m_levelName) : std::string() },
                { "percent", pl->getCurrentPercent() },
                { "attempts", pl->m_attempts },
            });
            if (pl->m_player1) {
                play.set("player_x", pl->m_player1->getPositionX());
                play.set("player_y", pl->m_player1->getPositionY());
                play.set("dead", pl->m_player1->m_isDead);
            }
            out.set("playing", play);
        }
        return reply(ok(out));
    }

    if (cmd == "menu") {
        CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.4f, MenuLayer::scene(false)));
        return reply(ok());
    }

    // ----- your own levels (My Levels)
    if (cmd == "my_levels_list") {
        std::vector<matjson::Value> list;
        if (auto levels = LocalLevelManager::get()->m_localLevels) {
            int i = 0;
            for (auto lvl : CCArrayExt<GJGameLevel*>(levels)) {
                list.push_back(matjson::makeObject({ { "index", i++ }, { "name", std::string(lvl->m_levelName) } }));
            }
        }
        return reply(ok(matjson::Value(list)));
    }

    if (cmd == "my_level_new") {
        auto level = GameLevelManager::get()->createNewLevel();
        if (!level) return reply(fail("Couldn't create a level"));
        auto name = str(req, "name", "Claude Level").substr(0, 20);
        level->m_levelName = name;
        auto raw = str(req, "level_string");
        if (!raw.empty()) {
#if GEODE_COMP_GD_VERSION >= 22091
            level->m_levelString = ZipUtils::compressString(raw, false, -1, 0);
#else
            level->m_levelString = ZipUtils::compressString(raw, false, 0);
#endif
        }
        auto open = str(req, "open");
        if (open == "edit") openEditor(level);
        else if (open == "play") playLevel(level);
        return reply(ok(matjson::makeObject({ { "name", name }, { "index", 0 } })));
    }

    if (cmd == "my_level_open") {
        auto level = findMyLevel(req);
        if (!level) return reply(fail("No level found with that index or name (see my_levels_list)"));
        if (str(req, "mode", "edit") == "play") playLevel(level);
        else openEditor(level);
        return reply(ok(matjson::makeObject({ { "name", std::string(level->m_levelName) } })));
    }

    // ----- online levels
    if (cmd == "online_level_open") {
        int id = static_cast<int>(num(req, "id"));
        if (id <= 0) return reply(fail("Give a level ID"));
        bool play = flag(req, "play");
        auto f = fetcher();
        f->m_done = [reply, play, id](GJGameLevel* level) {
            if (!level) return reply(fail(fmt::format("Couldn't find level {} (no internet, or it doesn't exist)", id)));
            Ref<GJGameLevel> keep = level;
            auto scene = LevelInfoLayer::scene(level, false);
            if (play) {
                if (auto page = scene->getChildByType<LevelInfoLayer>(0)) {
                    // Play downloads the level first if needed, then starts it
                    page->runAction(CCSequence::create(
                        CCDelayTime::create(0.6f),
                        CallFuncExt::create([page] { page->onPlay(nullptr); }),
                        nullptr
                    ));
                }
            }
            CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(0.4f, scene));
            reply(ok(matjson::makeObject({ { "name", std::string(keep->m_levelName) }, { "creator", std::string(keep->m_creatorName) } })));
        };
        GameLevelManager::get()->m_levelManagerDelegate = f;
        GameLevelManager::get()->getOnlineLevels(GJSearchObject::create(SearchType::Search, std::to_string(id)));
        return; // replies when the search is done
    }

    // Every object GD knows: its ID, sprite name and (with details) its kind and size.
    // Read straight from the game, so it is always complete for this GD version.
    if (cmd == "object_catalog") {
        auto box = ObjectToolbox::sharedState();
        if (!box) return reply(fail("GD's object list isn't loaded yet"));
        int from = static_cast<int>(num(req, "from", 1));
        int to = static_cast<int>(num(req, "to", 1000000));
        auto search = utils::string::toLower(str(req, "search"));
        bool details = flag(req, "details");
        int typeFilter = has(req, "type") ? static_cast<int>(num(req, "type")) : -1;
        int limit = std::clamp(static_cast<int>(num(req, "limit", details ? 300 : 5000)), 1, details ? 600 : 6000);
        std::vector<matjson::Value> list;
        int matched = 0;
        std::set<int> onlyIds;
        if (req["ids"].isArray()) for (auto& v : req["ids"]) onlyIds.insert(static_cast<int>(v.asDouble().unwrapOr(0)));
        for (auto& [id, frameName] : box->m_allKeys) {
            if (id < from || id > to) continue;
            if (!onlyIds.empty() && !onlyIds.contains(id)) continue;
            std::string frame = std::string(frameName);
            if (!search.empty() && utils::string::toLower(frame).find(search) == std::string::npos) continue;
            auto entry = matjson::makeObject({ { "id", id }, { "frame", frame } });
            if (details || typeFilter >= 0) {
                auto obj = GameObject::createWithKey(id);
                if (!obj) continue;
                int type = static_cast<int>(obj->m_objectType);
                if (typeFilter >= 0 && type != typeFilter) continue;
                entry.set("type", type);
                if (details) {
                    auto size = obj->getContentSize();
                    entry.set("w", size.width);
                    entry.set("h", size.height);
                    entry.set("trigger", obj->m_isTrigger);
                }
            }
            matched++;
            if (static_cast<int>(list.size()) < limit) list.push_back(entry);
        }
        return reply(ok(matjson::makeObject({ { "matched", matched }, { "objects", matjson::Value(list) } })));
    }

    // A picture of what GD shows right now
    if (cmd == "screenshot" || cmd == "editor_screenshot") {
        int w = 0, h = 0;
        auto png = screenshotBase64(std::clamp(static_cast<int>(num(req, "width", 800)), 160, 1600), flag(req, "hide_ui", true), w, h);
        if (png.empty()) return reply(fail("Couldn't take the picture"));
        return reply(ok(matjson::makeObject({ { "png_base64", png }, { "width", w }, { "height", h } })));
    }

    // ----- everything below needs the editor
    if (cmd.starts_with("editor_") || cmd.starts_with("level_")) {
        auto ed = needEditor(reply);
        if (!ed) return;

        if (cmd == "editor_get_objects") {
            double x0 = num(req, "x_min", -1e9), x1 = num(req, "x_max", 1e9);
            double y0 = num(req, "y_min", -1e9), y1 = num(req, "y_max", 1e9);
            int idFilter = static_cast<int>(num(req, "id", 0));
            int groupFilter = static_cast<int>(num(req, "group", 0));
            int limit = std::clamp(static_cast<int>(num(req, "limit", 300)), 1, 5000);
            int offset = std::max(0, static_cast<int>(num(req, "offset", 0)));
            bool full = flag(req, "full");
            std::vector<matjson::Value> list;
            int matched = 0;
            if (ed->m_objects) {
                for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) {
                    auto pos = levelPos(obj);
                    if (pos.x < x0 || pos.x > x1 || pos.y < y0 || pos.y > y1) continue;
                    if (idFilter && obj->m_objectID != idFilter) continue;
                    if (groupFilter) {
                        auto groups = utils::string::split(getProp(parseProps(objectString(obj, ed)), "57"), ".");
                        if (std::find(groups.begin(), groups.end(), std::to_string(groupFilter)) == groups.end()) continue;
                    }
                    if (matched++ < offset) continue;
                    if (static_cast<int>(list.size()) < limit) list.push_back(describeObject(obj, ed, full));
                }
            }
            return reply(ok(matjson::makeObject({ { "matched", matched }, { "objects", matjson::Value(list) } })));
        }

        if (cmd == "editor_add_objects") {
            std::string all;
            if (req["objects"].isArray()) {
                if (req["objects"].size() > 5000) return reply(fail("At most 5000 objects per call"));
                for (auto& o : req["objects"]) {
                    if (!has(o, "id")) return reply(fail("Every object needs an \"id\" (GD object ID, e.g. 1 = block, 8 = spike)"));
                    Props props;
                    setProp(props, "1", fmtNum(num(o, "id")));
                    setProp(props, "2", "0");
                    setProp(props, "3", "0");
                    applyFields(props, o);
                    if (!all.empty()) all += ";";
                    all += joinProps(props);
                }
            }
            auto raw = str(req, "raw");
            if (!raw.empty()) {
                if (!all.empty()) all += ";";
                all += objectsPart(raw);
            }
            if (all.empty()) return reply(fail("Nothing to add: give \"objects\" or \"raw\""));
            auto created = ed->createObjectsFromString(all, false, true);
            if (created) aiPointAt(ed, created, "placed " + plural(created->count(), "object"));
            return reply(ok(matjson::makeObject({ { "added", matjson::Value(uidsOf(created)) } })));
        }

        if (cmd == "editor_delete_objects") {
            std::vector<GameObject*> doomed;
            if (flag(req, "all")) {
                if (ed->m_objects) for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) doomed.push_back(obj);
            } else if (req["uids"].isArray()) {
                auto map = objectsByUid(ed);
                for (auto& u : req["uids"]) {
                    auto it = map.find(static_cast<int>(u.asDouble().unwrapOr(-1)));
                    if (it != map.end()) doomed.push_back(it->second);
                }
            } else {
                return reply(fail("Give \"uids\" (from editor_get_objects) or \"all\": true"));
            }
            if (!doomed.empty() && !flag(req, "all")) {
                auto arr = CCArray::create();
                for (auto o : doomed) arr->addObject(o);
                aiPointAt(ed, arr, "deleted " + plural(doomed.size(), "object"));
            }
            removeObjects(ed, doomed, !flag(req, "all"));
            return reply(ok(matjson::makeObject({ { "deleted", static_cast<int>(doomed.size()) } })));
        }

        if (cmd == "editor_edit_objects") {
            if (!req["uids"].isArray()) return reply(fail("Give \"uids\" and \"set\""));
            auto changes = req["set"];
            auto map = objectsByUid(ed);
            std::vector<matjson::Value> results;
            auto touched = CCArray::create();
            for (auto& u : req["uids"]) {
                int uid = static_cast<int>(u.asDouble().unwrapOr(-1));
                auto it = map.find(uid);
                if (it == map.end()) continue;
                auto props = parseProps(objectString(it->second, ed));
                applyFields(props, changes);
                removeObjects(ed, { it->second }, true);
                auto created = ed->createObjectsFromString(joinProps(props), false, true);
                auto ids = uidsOf(created);
                if (created) touched->addObjectsFromArray(created);
                results.push_back(matjson::makeObject({ { "old_uid", uid }, { "new_uid", ids.empty() ? matjson::Value() : ids[0] } }));
            }
            aiPointAt(ed, touched, "edited " + plural(results.size(), "object"));
            return reply(ok(matjson::makeObject({ { "edited", matjson::Value(results) } })));
        }

        // What the player has selected in the editor, or select objects for them
        if (cmd == "editor_selection") {
            auto ui = ed->m_editorUI;
            if (!ui) return reply(fail("The editor isn't ready"));
            auto action = str(req, "action", "get");
            if (action == "clear") {
                ui->deselectAll();
            } else if (action == "set" || action == "add") {
                if (action == "set") ui->deselectAll();
                auto map = objectsByUid(ed);
                auto arr = CCArray::create();
                if (req["uids"].isArray()) {
                    for (auto& u : req["uids"]) {
                        auto it = map.find(static_cast<int>(u.asDouble().unwrapOr(-1)));
                        if (it != map.end()) arr->addObject(it->second);
                    }
                }
                if (arr->count()) {
                    ui->selectObjects(arr, true);
                    aiPointAt(ed, arr, "selected " + plural(arr->count(), "object"));
                }
                ui->updateButtons();
            }
            std::vector<matjson::Value> list;
            bool full = flag(req, "full");
            if (auto sel = ui->getSelectedObjects()) {
                for (auto obj : CCArrayExt<GameObject*>(sel)) list.push_back(describeObject(obj, ed, full));
            }
            return reply(ok(matjson::makeObject({ { "selected", matjson::Value(list) } })));
        }

        // Which group IDs are used (and how often), and free ones to use next
        if (cmd == "editor_groups") {
            std::map<int, int> counts;
            if (ed->m_objects) {
                for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) {
                    for (int g : groupsOf(obj, ed)) counts[g]++;
                }
            }
            // triggers that target a group count as "using" it too, so free groups really are free
            std::set<int> targeted;
            if (ed->m_objects) {
                for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) {
                    if (!obj->m_isTrigger) continue;
                    auto props = parseProps(objectString(obj, ed));
                    for (auto key : { "51", "71" }) {
                        if (auto n = utils::numFromString<int>(getProp(props, key))) if (n.unwrap() > 0) targeted.insert(n.unwrap());
                    }
                }
            }
            int want = std::clamp(static_cast<int>(num(req, "free", 10)), 0, 200);
            int start = std::max(1, static_cast<int>(num(req, "free_from", 1)));
            std::vector<matjson::Value> free;
            for (int g = start; g < 10000 && static_cast<int>(free.size()) < want; g++) {
                if (!counts.contains(g) && !targeted.contains(g)) free.push_back(g);
            }
            std::vector<matjson::Value> used;
            for (auto& [g, c] : counts) used.push_back(matjson::makeObject({ { "group", g }, { "objects", c }, { "targeted", targeted.contains(g) } }));
            return reply(ok(matjson::makeObject({ { "used", matjson::Value(used) }, { "free", matjson::Value(free) } })));
        }

        if (cmd == "editor_set_color") {
            int channel = static_cast<int>(num(req, "channel"));
            auto settings = ed->m_levelSettings ? ed->m_levelSettings->m_effectManager : nullptr;
            if (!settings || channel <= 0) return reply(fail("Give a color channel (1-999, or 1000 = BG, 1001 = Ground, 1002 = Line, 1009 = Ground 2)"));
#ifdef GEODE_IS_IOS
            auto& vec = settings->m_colorActionVector;
            auto action = channel < static_cast<int>(vec.size()) ? vec[channel] : nullptr;
#else
            auto action = settings->getColorAction(channel);
#endif
            if (!action) return reply(fail("That color channel doesn't exist"));
            ccColor3B color = {
                static_cast<GLubyte>(std::clamp(num(req, "r", 255), 0.0, 255.0)),
                static_cast<GLubyte>(std::clamp(num(req, "g", 255), 0.0, 255.0)),
                static_cast<GLubyte>(std::clamp(num(req, "b", 255), 0.0, 255.0)),
            };
            action->m_fromColor = color;
            action->m_toColor = color;
            action->m_color = color;
            if (has(req, "blending")) action->m_blending = flag(req, "blending");
            if (has(req, "opacity")) {
                float op = static_cast<float>(std::clamp(num(req, "opacity", 1), 0.0, 1.0));
                action->m_fromOpacity = op;
                action->m_toOpacity = op;
                action->m_currentOpacity = op;
            }
#ifdef GEODE_IS_IOS
            // also set it in the live editor (no transferDefaultColors on iOS)
            if (ed->m_effectManager && channel < static_cast<int>(ed->m_effectManager->m_colorActionVector.size())) {
                if (auto live = ed->m_effectManager->m_colorActionVector[channel]) {
                    live->m_fromColor = live->m_toColor = live->m_color = color;
                    live->m_blending = action->m_blending;
                    live->m_fromOpacity = live->m_toOpacity = live->m_currentOpacity = action->m_fromOpacity;
                }
            }
#else
            if (ed->m_effectManager) {
                ed->transferDefaultColors(settings, ed->m_effectManager);
                ed->m_effectManager->calculateBaseActiveColors();
                ed->m_effectManager->processInheritedColors();
            }
#endif
            return reply(ok());
        }

        if (cmd == "editor_camera") {
            auto layer = ed->m_objectLayer;
            float zoom = static_cast<float>(std::clamp(num(req, "zoom", layer->getScale()), 0.1, 4.0));
            auto win = CCDirector::sharedDirector()->getWinSize();
            CCPoint mid = { win.width / 2, win.height / 2 };
            auto center = layer->convertToNodeSpace(mid);
            CCPoint target = {
                static_cast<float>(num(req, "x", center.x)),
                has(req, "y") ? static_cast<float>(num(req, "y")) + EDITOR_Y_OFFSET : center.y,
            };
            layer->setScale(zoom);
            layer->setPosition(mid - target * zoom);
            aiPoint(ed, target, "looking here");
            return reply(ok());
        }

        if (cmd == "editor_playtest") {
            if (!ed->m_editorUI) return reply(fail("The editor isn't ready"));
            if (str(req, "action", "start") == "stop") ed->m_editorUI->onStopPlaytest(nullptr);
            else ed->m_editorUI->onPlaytest(nullptr);
            return reply(ok());
        }

        if (cmd == "level_export") {
            std::string level = ed->getLevelString();
            return reply(ok(matjson::makeObject({
                { "name", ed->m_level ? std::string(ed->m_level->m_levelName) : std::string() },
                { "level_string", level },
            })));
        }

        if (cmd == "level_import") {
            auto raw = str(req, "level_string");
            if (raw.empty()) return reply(fail("Give a level_string"));
            if (flag(req, "replace", true) && ed->m_objects) {
                std::vector<GameObject*> all;
                for (auto obj : CCArrayExt<GameObject*>(ed->m_objects)) all.push_back(obj);
                removeObjects(ed, all, false);
            }
            auto created = ed->createObjectsFromString(objectsPart(raw), false, true);
            if (created) aiPointAt(ed, created, "loaded " + plural(created->count(), "object"));
            return reply(ok(matjson::makeObject({ { "added", created ? static_cast<int>(created->count()) : 0 } })));
        }
    }

    reply(fail(fmt::format("Unknown command \"{}\"", cmd)));
}

// ---------------------------------------------------------------------------
// Remote connection (phones): commands come through Supabase, under your pair code
// (database functions from supabase/connect.sql; only the publishable key is used)
// ---------------------------------------------------------------------------

static constexpr auto DEFAULT_SUPABASE_URL = "https://iquxydvgngzdgvuwjvve.supabase.co";
static constexpr auto DEFAULT_SUPABASE_KEY = "sb_publishable_nQXmv-XW2atY0H74aNL4bQ_hxR6Kp12";

static std::string supabaseUrl() {
    auto url = Mod::get()->getSettingValue<std::string>("supabase-url");
    if (url.empty()) url = DEFAULT_SUPABASE_URL;
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

static std::string supabaseKey() {
    auto key = Mod::get()->getSettingValue<std::string>("supabase-key");
    return key.empty() ? DEFAULT_SUPABASE_KEY : key;
}

static void setTimeout(web::WebRequest& req, int secs);

static std::string newPairCode() {
    static constexpr char chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::string code;
    for (int i = 0; i < 12; i++) {
        if (i == 4 || i == 8) code += '-';
        code += chars[geode::utils::random::generate<uint64_t>() % (sizeof(chars) - 1)];
    }
    return code;
}

static std::string pairCode() {
    auto code = Mod::get()->getSavedValue<std::string>("pair-code", "");
    if (code.size() < 12) {
        code = newPairCode();
        Mod::get()->setSavedValue<std::string>("pair-code", code);
    }
    return code;
}

class RelayPoller : public CCObject {
public:
    async::TaskHolder<web::WebResponse> m_pollTask;
    std::array<async::TaskHolder<web::WebResponse>, 24> m_sendTasks; // used in turn
    size_t m_nextSend = 0;
    std::unordered_set<std::string> m_handled;
    bool m_polling = false;
    int m_failures = 0;
    std::string m_status = "Starting...";
    std::chrono::steady_clock::time_point m_lastCommand {};
    bool m_hadCommand = false;

    static RelayPoller* get() {
        static RelayPoller* p = [] {
            auto p = new RelayPoller();
            p->retain(); // lives for the whole game
            return p;
        }();
        return p;
    }

    void start() {
        CCDirector::sharedDirector()->getScheduler()->scheduleSelector(
            schedule_selector(RelayPoller::tick), this, 0.6f, false);
    }

    std::string rpc(char const* fn) const {
        return fmt::format("{}/rest/v1/rpc/{}", supabaseUrl(), fn);
    }

    web::WebRequest request(matjson::Value body) {
        web::WebRequest req;
        setTimeout(req, 15);
        req.header("apikey", supabaseKey());
        req.bodyJSON(body);
        return req;
    }

    // keeps each upload alive until it's done
    void fire(web::WebRequest req, std::string method, std::string url) {
        auto& holder = m_sendTasks[m_nextSend++ % m_sendTasks.size()];
        holder.spawn(req.send(method, url), [](web::WebResponse res) {
            if (!res.ok()) log::warn("[connect] relay upload failed: HTTP {}", res.code());
        });
    }

    void tick(float) {
        if (m_polling || !Mod::get()->getSettingValue<bool>("remote")) return;
        m_polling = true;
        auto req = this->request(matjson::makeObject({ { "p_code", pairCode() } }));
        m_pollTask.spawn(req.post(this->rpc("connect_poll")), [this](web::WebResponse res) {
            m_polling = false;
            if (!res.ok()) {
                m_failures++;
                m_status = res.code() == 404
                    ? "Supabase isn't set up (run connect.sql)"
                    : res.code() == 401 || res.code() == 403
                    ? "Supabase refused it (check the key)"
                    : fmt::format("Can't reach Supabase (HTTP {})", res.code());
                return;
            }
            m_failures = 0;
            m_status = "Waiting for the AI";
            auto json = res.json().unwrapOr(matjson::Value());
            if (!json.isArray()) return;
            std::vector<std::pair<int64_t, std::string>> cmds;
            for (auto& row : json) {
                auto id = static_cast<int64_t>(row["id"].asDouble().unwrapOr(0));
                if (!id || m_handled.contains(std::to_string(id))) continue;
                cmds.push_back({ id, row["payload"].asString().unwrapOr("") });
            }
            std::sort(cmds.begin(), cmds.end()); // ids count up in the order they were sent
            for (auto& [id, payload] : cmds) this->run(id, payload);
        });
    }

    void run(int64_t id, std::string payload) {
        m_handled.insert(std::to_string(id));
        m_lastCommand = std::chrono::steady_clock::now();
        m_hadCommand = true;
        auto answered = std::make_shared<bool>(false);
        Reply reply = [this, id, answered](matjson::Value v) {
            if (*answered) return;
            *answered = true;
            auto req = this->request(matjson::makeObject({
                { "p_code", pairCode() },
                { "p_id", static_cast<std::intmax_t>(id) }, // a whole number: Supabase rejects "5.0" for a bigint
                { "p_result", v.dump(matjson::NO_INDENTATION) },
            }));
            this->fire(std::move(req), "POST", this->rpc("connect_reply"));
        };
        auto parsed = matjson::parse(payload);
        if (!parsed) return reply(fail("Bad command"));
        try {
            dispatch(parsed.unwrap(), reply);
        } catch (std::exception const& e) {
            reply(fail(fmt::format("GD error: {}", e.what())));
        }
    }

    std::string lastCommandText() const {
        if (!m_hadCommand) return "No AI has connected yet";
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - m_lastCommand).count();
        if (secs < 60) return fmt::format("AI connected {}s ago", secs);
        return fmt::format("AI connected {}m ago", secs / 60);
    }
};

// Runs on the server thread: hands the command to GD's main thread and waits for the answer
static std::string handleRequest(std::string const& path, std::string const& body, bool) {
    if (path == "/ping") return R"({"ok":true,"data":"pong"})";
    if (path != "/cmd") return R"({"ok":false,"error":"unknown path"})";
    auto parsed = matjson::parse(body);
    if (!parsed) return R"({"ok":false,"error":"body must be JSON"})";
    auto req = parsed.unwrap();

    auto promise = std::make_shared<std::promise<std::string>>();
    auto answered = std::make_shared<std::atomic_bool>(false);
    auto future = promise->get_future();
    Loader::get()->queueInMainThread([promise, answered, req] {
        Reply reply = [promise, answered](matjson::Value v) {
            if (answered->exchange(true)) return;
            promise->set_value(v.dump(matjson::NO_INDENTATION));
        };
        try {
            dispatch(req, reply);
        } catch (std::exception const& e) {
            reply(fail(fmt::format("GD error: {}", e.what())));
        }
    });
    if (future.wait_for(std::chrono::seconds(25)) != std::future_status::ready) {
        answered->store(true);
        return R"({"ok":false,"error":"GD didn't answer in time"})";
    }
    return future.get();
}

// ---------------------------------------------------------------------------
// Start the server when the mod loads
// ---------------------------------------------------------------------------

static std::string s_serverError;
static bool s_serverStarted = false;

$on_mod(Loaded) {
#ifndef GEODE_IS_DESKTOP
    return; // phones use the remote connection (pair code) instead
#endif
    if (!Mod::get()->getSettingValue<bool>("enabled")) return;
    int port = static_cast<int>(Mod::get()->getSettingValue<int64_t>("port"));
    s_serverError = startConnectServer(port, handleRequest);
    s_serverStarted = s_serverError.empty();
    if (s_serverStarted) log::info("[connect] Listening on 127.0.0.1:{}", port);
    else log::error("[connect] Couldn't start: {}", s_serverError);
}

// ---------------------------------------------------------------------------
// Self-updater (same as the other mods)
// ---------------------------------------------------------------------------

#if GEODE_COMP_GD_VERSION >= 22091
static constexpr auto RELEASE_BASE = "https://github.com/pester33/Connect/releases/download/latest-build-2.2091/";
#else
static constexpr auto RELEASE_BASE = "https://github.com/pester33/Connect/releases/download/latest-build/";
#endif

static void setTimeout(web::WebRequest& req, int secs) {
#if GEODE_COMP_GD_VERSION >= 22091
    req.timeout(asp::Duration::fromSecs(secs));
#else
    req.timeout(std::chrono::seconds(secs));
#endif
}

static async::TaskHolder<web::WebResponse> s_updateTask;
static bool s_updateBusy = false;

static void installUpdate(std::string version) {
    if (s_updateBusy) return;
    s_updateBusy = true;
    auto url = fmt::format("{}{}.geode", RELEASE_BASE, Mod::get()->getID());
    auto loading = Notification::create("Downloading Connect update...", NotificationIcon::Loading, 0.f);
    loading->show();
    web::WebRequest req;
    setTimeout(req, 90);
    s_updateTask.spawn(req.get(url), [loading = Ref(loading), version](web::WebResponse res) {
        s_updateBusy = false;
        loading->hide();
        auto const& data = res.data();
        if (!res.ok() || data.size() < 4 || data[0] != 'P' || data[1] != 'K') {
            Notification::create(fmt::format("Update failed to download (HTTP {})", res.code()), NotificationIcon::Error, 3.f)->show();
            return;
        }
        if (!file::writeBinarySafe(Mod::get()->getPackagePath(), data)) {
            Notification::create("Update failed to install", NotificationIcon::Error, 3.f)->show();
            return;
        }
        createQuickPopup("Update installed", fmt::format("Connect MCP AI <cg>{}</c> is installed.\nRestart GD to use it.", version),
            "Later", "Restart", [](auto, bool restart) { if (restart) game::restart(true); });
    });
}

static void checkForUpdate() {
    web::WebRequest req;
    setTimeout(req, 20);
    s_updateTask.spawn(req.get(fmt::format("{}version.txt", RELEASE_BASE)), [](web::WebResponse res) {
        if (!res.ok()) return;
        auto latest = VersionInfo::parse(utils::string::trim(res.string().unwrapOr("")));
        if (!latest || !(latest.unwrap() > Mod::get()->getVersion())) return;
        auto version = latest.unwrap().toVString();
        createQuickPopup("Connect MCP AI",
            fmt::format("A new version is out: <cg>{}</c> (you have {}).\nUpdate now?", version, Mod::get()->getVersion().toVString()),
            "Later", "Update", [version](auto, bool update) { if (update) installUpdate(version); });
    });
}


// ---------------------------------------------------------------------------
// The Connect popup: pair code, status
// ---------------------------------------------------------------------------

class ConnectPopup : public Popup {
protected:
    static constexpr float W = 320.f;
    static constexpr float H = 230.f;
    CCNode* m_content = nullptr;

    bool init() {
        if (!Popup::init(W, H)) return false;
        this->setTitle("Connect MCP AI");
        this->rebuild();
        this->schedule(schedule_selector(ConnectPopup::refresh), 1.f);
        return true;
    }

    void refresh(float) { this->rebuild(); }

    CCLabelBMFont* text(std::string const& str, char const* font, float scale, CCPoint pos, ccColor3B color = { 255, 255, 255 }) {
        auto lbl = CCLabelBMFont::create(str.c_str(), font);
        lbl->setScale(scale);
        lbl->setColor(color);
        lbl->setPosition(pos);
        lbl->limitLabelWidth(W - 30.f, scale, 0.2f);
        m_content->addChild(lbl);
        return lbl;
    }

    void rebuild() {
        if (m_content) m_content->removeFromParent();
        m_content = CCNode::create();
        m_mainLayer->addChild(m_content);
        auto menu = CCMenu::create();
        menu->setPosition({ 0.f, 0.f });
        m_content->addChild(menu);
        auto relay = RelayPoller::get();

#ifdef GEODE_IS_DESKTOP
        this->text(s_serverStarted ? "This PC: ready, no code needed" : fmt::format("This PC: off ({})", s_serverError.empty() ? "turned off in settings" : s_serverError),
            "chatFont.fnt", 0.6f, { W / 2, H - 50.f }, s_serverStarted ? ccColor3B { 140, 255, 140 } : ccColor3B { 255, 150, 150 });
        this->text("Pair code (for using another device):", "chatFont.fnt", 0.5f, { W / 2, H - 75.f }, { 200, 200, 200 });
#else
        this->text("Your pair code for the AI app:", "chatFont.fnt", 0.6f, { W / 2, H - 55.f }, { 200, 210, 255 });
#endif
        auto codeBg = CCLayerColor::create({ 0, 0, 0, 90 }, 240.f, 36.f);
        codeBg->setPosition({ W / 2 - 120.f, H - 120.f });
        m_content->addChild(codeBg);
        this->text(pairCode(), "bigFont.fnt", 0.6f, { W / 2, H - 102.f });

        auto copy = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Copy", "goldFont.fnt", "GJ_button_01.png", 0.7f), [](auto) {
            utils::clipboard::write(pairCode());
            Notification::create("Pair code copied", NotificationIcon::Success)->show();
        });
        copy->setPosition({ W / 2 - 55.f, H - 145.f });
        menu->addChild(copy);
        auto fresh = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("New code", "goldFont.fnt", "GJ_button_04.png", 0.7f), [this](auto) {
            createQuickPopup("New pair code", "Make a new code? The old one stops working, so you'll need to put the new one in Claude Desktop.",
                "Cancel", "New code", [this](auto, bool yes) {
                    if (!yes) return;
                    Mod::get()->setSavedValue<std::string>("pair-code", newPairCode());
                    this->rebuild();
                });
        });
        fresh->setPosition({ W / 2 + 60.f, H - 145.f });
        menu->addChild(fresh);

        bool remoteOn = Mod::get()->getSettingValue<bool>("remote");
        this->text(remoteOn ? relay->m_status : "Remote connection is off in settings", "chatFont.fnt", 0.5f, { W / 2, 48.f },
            remoteOn && relay->m_failures == 0 ? ccColor3B { 200, 200, 200 } : ccColor3B { 255, 150, 150 });
        this->text(relay->lastCommandText(), "chatFont.fnt", 0.55f, { W / 2, 28.f }, relay->m_hadCommand ? ccColor3B { 140, 255, 140 } : ccColor3B { 200, 200, 200 });
    }

public:
    static ConnectPopup* create() {
        auto ret = new ConnectPopup();
        if (ret->init()) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};


// ---------------------------------------------------------------------------
// AI button in the editor: show / hide the AI cursor
// ---------------------------------------------------------------------------

class $modify(ConnectEditorUI, EditorUI) {
    bool init(LevelEditorLayer* layer) {
        if (!EditorUI::init(layer)) return false;
        auto spr = ButtonSprite::create("AI", "bigFont.fnt", aiCursorEnabled() ? "GJ_button_02.png" : "GJ_button_04.png", 0.6f);
        spr->setScale(0.6f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ConnectEditorUI::onAICursor));
        btn->setID("ai-cursor-button"_spr);
        if (auto menu = this->getChildByID("undo-menu")) {
            menu->addChild(btn);
            menu->updateLayout();
        } else {
            auto menu2 = CCMenu::create();
            menu2->setID("ai-cursor-menu"_spr);
            auto win = CCDirector::sharedDirector()->getWinSize();
            menu2->setPosition({ 30.f, win.height - 80.f });
            menu2->addChild(btn);
            this->addChild(menu2);
        }
        return true;
    }

    void onAICursor(CCObject* sender) {
        bool on = !aiCursorEnabled();
        Mod::get()->setSavedValue("show-ai-cursor", on);
        if (auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender)) {
            if (auto spr = typeinfo_cast<ButtonSprite*>(btn->getNormalImage())) spr->updateBGImage(on ? "GJ_button_02.png" : "GJ_button_04.png");
        }
        if (on) aiCursor(m_editorLayer, true);
        Notification::create(on ? fmt::format("{} cursor on", s_aiName) : fmt::format("{} cursor off", s_aiName), NotificationIcon::Info)->show();
    }
};

class $modify(ConnectMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        // a small button to open the Connect popup
        auto icon = CCLabelBMFont::create("AI", "bigFont.fnt");
        icon->setScale(0.55f);
        auto spr = CircleButtonSprite::create(icon, CircleBaseColor::Blue, CircleBaseSize::Small);
        auto btn = CCMenuItemExt::createSpriteExtra(spr, [](auto) {
            if (auto p = ConnectPopup::create()) p->show();
        });
        btn->setID("connect-button"_spr);
        if (auto right = this->getChildByID("right-side-menu")) {
            right->addChild(btn);
            right->updateLayout();
        } else {
            auto menu = CCMenu::create();
            auto win = CCDirector::sharedDirector()->getWinSize();
            menu->setPosition({ win.width - 30.f, win.height / 2 });
            menu->addChild(btn);
            this->addChild(menu);
        }

        static bool firstTime = true;
        if (firstTime) {
            firstTime = false;
            RelayPoller::get()->start();
            if (!s_serverError.empty()) {
                Notification::create(fmt::format("Connect MCP AI couldn't start: {}", s_serverError), NotificationIcon::Error, 5.f)->show();
            } else if (s_serverStarted) {
                Notification::create("Connect MCP AI is ready", NotificationIcon::Success, 2.f)->show();
            }
#ifndef GEODE_IS_DESKTOP
            Notification::create("Connect: tap the AI button for your pair code", NotificationIcon::Info, 3.f)->show();
#endif
            if (Mod::get()->getSettingValue<bool>("check-updates")) checkForUpdate();
        }
        return true;
    }
};
