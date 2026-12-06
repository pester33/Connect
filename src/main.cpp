#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/random.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Popup.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>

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

static matjson::Value describeObject(GameObject* obj, LevelEditorLayer* editor, bool full) {
    auto saved = objectString(obj, editor);
    auto props = parseProps(saved);
    auto pos = obj->getPosition();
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
    // the same way GD opens your own levels: the level's page, then Edit
    auto scene = EditLevelLayer::scene(level);
    if (auto page = scene->getChildByType<EditLevelLayer>(0)) {
        page->runAction(CCSequence::create(
            CCDelayTime::create(0.2f),
            CallFuncExt::create([page] { page->onEdit(nullptr); }),
            nullptr
        ));
    }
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

static void dispatch(matjson::Value const& req, Reply reply) {
    auto cmd = str(req, "cmd");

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
                    auto pos = obj->getPosition();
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
            removeObjects(ed, doomed, !flag(req, "all"));
            return reply(ok(matjson::makeObject({ { "deleted", static_cast<int>(doomed.size()) } })));
        }

        if (cmd == "editor_edit_objects") {
            if (!req["uids"].isArray()) return reply(fail("Give \"uids\" and \"set\""));
            auto changes = req["set"];
            auto map = objectsByUid(ed);
            std::vector<matjson::Value> results;
            for (auto& u : req["uids"]) {
                int uid = static_cast<int>(u.asDouble().unwrapOr(-1));
                auto it = map.find(uid);
                if (it == map.end()) continue;
                auto props = parseProps(objectString(it->second, ed));
                applyFields(props, changes);
                removeObjects(ed, { it->second }, true);
                auto created = ed->createObjectsFromString(joinProps(props), false, true);
                auto ids = uidsOf(created);
                results.push_back(matjson::makeObject({ { "old_uid", uid }, { "new_uid", ids.empty() ? matjson::Value() : ids[0] } }));
            }
            return reply(ok(matjson::makeObject({ { "edited", matjson::Value(results) } })));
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
            CCPoint target = { static_cast<float>(num(req, "x", center.x)), static_cast<float>(num(req, "y", center.y)) };
            layer->setScale(zoom);
            layer->setPosition(mid - target * zoom);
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
            return reply(ok(matjson::makeObject({ { "added", created ? static_cast<int>(created->count()) : 0 } })));
        }
    }

    reply(fail(fmt::format("Unknown command \"{}\"", cmd)));
}

// ---------------------------------------------------------------------------
// Remote connection (phones): commands come through Firebase, under your pair code
// ---------------------------------------------------------------------------

static constexpr auto FIREBASE_URL = "https://playground-z-1daf9-default-rtdb.firebaseio.com";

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

    std::string base() const {
        return fmt::format("{}/connect/{}", FIREBASE_URL, pairCode());
    }

    web::WebRequest request() {
        web::WebRequest req;
        setTimeout(req, 15);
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
        m_pollTask.spawn(this->request().get(this->base() + "/cmd.json"), [this](web::WebResponse res) {
            m_polling = false;
            if (!res.ok()) {
                m_failures++;
                m_status = res.code() == 401 || res.code() == 403
                    ? "Firebase refused it (check the database rules)"
                    : fmt::format("Can't reach Firebase (HTTP {})", res.code());
                return;
            }
            m_failures = 0;
            m_status = "Waiting for Claude";
            auto json = res.json().unwrapOr(matjson::Value());
            if (!json.isObject()) return;
            std::vector<std::pair<std::string, std::string>> cmds;
            for (auto& [id, value] : json) {
                if (m_handled.contains(id)) continue;
                cmds.push_back({ id, value["p"].asString().unwrapOr("") });
            }
            std::sort(cmds.begin(), cmds.end()); // Firebase push IDs sort by time
            for (auto& [id, payload] : cmds) this->run(id, payload);
        });
    }

    void run(std::string id, std::string payload) {
        m_handled.insert(id);
        m_lastCommand = std::chrono::steady_clock::now();
        m_hadCommand = true;
        auto answered = std::make_shared<bool>(false);
        Reply reply = [this, id, answered](matjson::Value v) {
            if (*answered) return;
            *answered = true;
            // the answer goes back as a string, so Firebase can't reshape it
            auto put = this->request();
            put.bodyJSON(matjson::makeObject({ { "r", v.dump(matjson::NO_INDENTATION) } }));
            this->fire(std::move(put), "PUT", this->base() + "/res/" + id + ".json");
            this->fire(this->request(), "DELETE", this->base() + "/cmd/" + id + ".json");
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
        if (!m_hadCommand) return "Claude hasn't connected yet";
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - m_lastCommand).count();
        if (secs < 60) return fmt::format("Claude connected {}s ago", secs);
        return fmt::format("Claude connected {}m ago", secs / 60);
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
        createQuickPopup("Update installed", fmt::format("Connect <cg>{}</c> is installed.\nRestart GD to use it.", version),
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
        createQuickPopup("Connect",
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
        this->setTitle("Connect");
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
        this->text("Put this code in Claude Desktop:", "chatFont.fnt", 0.6f, { W / 2, H - 55.f }, { 200, 210, 255 });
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
                Notification::create(fmt::format("Connect couldn't start: {}", s_serverError), NotificationIcon::Error, 5.f)->show();
            } else if (s_serverStarted) {
                Notification::create("Connect is ready for Claude", NotificationIcon::Success, 2.f)->show();
            }
#ifndef GEODE_IS_DESKTOP
            Notification::create("Connect: tap the AI button for your pair code", NotificationIcon::Info, 3.f)->show();
#endif
            if (Mod::get()->getSettingValue<bool>("check-updates")) checkForUpdate();
        }
        return true;
    }
};
