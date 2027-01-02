#include "game/game_data.hpp"

#include "audio/synth.hpp"
#include "game/json.hpp"
#include "game/sophia_intent.hpp"
#include "voxel/common.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

namespace vf::game {

namespace {

template <class T>
const T* findById(const std::vector<T>& v, const std::string& id)
{
    for (const T& e : v)
        if (e.id == id)
            return &e;
    return nullptr;
}

std::string text(const Json& o, const char* key, const std::string& def = {})
{
    const Json* v = o.find(key);
    return v ? v->str(def) : def;
}

float number(const Json& o, const char* key, float def)
{
    const Json* v = o.find(key);
    return v ? float(v->num(def)) : def;
}

bool flagOf(const Json& o, const char* key, bool def)
{
    const Json* v = o.find(key);
    return v ? v->boolean(def) : def;
}

int material(const Json& o, const char* key)
{
    const Json* v = o.find(key);
    const double m = v ? v->num(-1) : -1;
    return (m >= 0 && m < vf::voxel::kPaletteN) ? int(m) : -1;
}

bool vec3Of(const Json& o, const char* key, glm::vec3& out)
{
    const Json* v = o.find(key);
    if (!v || v->type != Json::Type::Array || v->arr.size() != 3)
        return false;
    for (int c = 0; c < 3; ++c) {
        if (v->arr[size_t(c)].type != Json::Type::Number)
            return false;
        out[c] = float(v->arr[size_t(c)].n);
    }
    return true;
}

std::vector<std::string> strings(const Json& o, const char* key)
{
    std::vector<std::string> out;
    if (const Json* v = o.find(key); v && v->type == Json::Type::Array)
        for (const Json& e : v->arr)
            out.push_back(e.str());
    return out;
}

// SophWhen: "needs", "unless", "nights": [from, to] (to may be left out), "hours", "cool".
bool whenOf(const Json& o, SophWhen& w)
{
    w.needs = strings(o, "needs");
    w.unless = strings(o, "unless");
    if (const Json* n = o.find("nights")) {
        if (n->arr.empty() || n->arr.size() > 2)
            return false;
        w.nightFrom = int(n->arr[0].num(0));
        if (n->arr.size() == 2)
            w.nightTo = int(n->arr[1].num(0));
    }
    if (const Json* hours = o.find("hours"))
        for (const Json& h : hours->arr) {
            if (h.arr.size() != 2 || h.arr[0].n == h.arr[1].n)
                return false;
            w.hours.emplace_back(float(h.arr[0].n), float(h.arr[1].n));
        }
    if (o.find("cool"))
        w.cool = flagOf(o, "cool", false) ? 1 : 0;
    return true;
}

// The entries of a top-level list; an absent key is an empty list.
const std::vector<Json>& list(const Json& root, const char* key)
{
    static const std::vector<Json> kNone;
    const Json* v = root.find(key);
    return (v && v->type == Json::Type::Array) ? v->arr : kNone;
}

bool parseEffects(const Json& o, const std::string& owner, std::vector<Effect>& out,
                  std::string& err)
{
    for (const Json& e : list(o, "effects")) {
        if (e.type != Json::Type::Object || e.keys.empty() || e.keys.size() > 3) {
            err = "effects of '" + owner + "': each effect is an object with one effect key "
                  "(and optional \"when\" / \"unless\")";
            return false;
        }
        Effect fx;
        std::string k;
        bool haveKind = false, haveWhen = false, haveUnless = false;
        for (size_t i = 0; i < e.keys.size(); ++i) {
            const std::string& key = e.keys[i];
            const Json& value = e.arr[i];
            if (key == "when" || key == "unless") {
                bool& seen = key == "when" ? haveWhen : haveUnless;
                if (seen || value.type != Json::Type::String || value.s.empty()) {
                    err = "effects of '" + owner + "': \"" + key +
                          "\" must be a flag name";
                    return false;
                }
                seen = true;
                (key == "when" ? fx.when : fx.unless) = value.s;
                continue;
            }
            if (haveKind) {
                err = "effects of '" + owner + "': each effect has one effect key";
                return false;
            }
            haveKind = true;
            k = key;
            fx.arg = value.str();
        }
        if (!haveKind) {
            err = "effects of '" + owner + "': an effect needs an effect key";
            return false;
        }
        if (k == "flag")
            fx.kind = Effect::Kind::Flag;
        else if (k == "light")
            fx.kind = Effect::Kind::Light;
        else if (k == "dark") // a region's lamp goes out
            fx.kind = Effect::Kind::Dark;
        else if (k == "sun")
            fx.kind = Effect::Kind::Sun;
        else if (k == "sound")
            fx.kind = Effect::Kind::Sound;
        else if (k == "message")
            fx.kind = Effect::Kind::Message;
        else if (k == "win")
            fx.kind = Effect::Kind::Win;
        else if (k == "voice")
            fx.kind = Effect::Kind::Voice;
        else if (k == "drink")
            fx.kind = Effect::Kind::Drink;
        else if (k == "eat")
            fx.kind = Effect::Kind::Eat;
        else if (k == "stage")
            fx.kind = Effect::Kind::Stage;
        else if (k == "order") // a sophia.actions id: she is asked to do it
            fx.kind = Effect::Kind::Order;
        else {
            err = "effects of '" + owner + "': unknown effect '" + k + "'";
            return false;
        }
        const bool bare = fx.kind == Effect::Kind::Drink || fx.kind == Effect::Kind::Eat;
        if ((fx.arg.empty() && !bare) || (fx.kind == Effect::Kind::Sun && fx.arg != "night" &&
                               fx.arg != "day")) {
            err = "effects of '" + owner + "': bad value for '" + k + "'";
            return false;
        }
        out.push_back(std::move(fx));
    }
    return true;
}

void parseAudio(const Json& a, AudioDef& out)
{
    const auto members = [&](const char* key, const auto& fn) {
        if (const Json* o = a.find(key); o && o->type == Json::Type::Object)
            for (size_t i = 0; i < o->keys.size(); ++i)
                fn(o->keys[i], o->arr[i]);
    };
    members("sounds", [&](const std::string& name, const Json& v) {
        std::vector<std::string>& files = out.sounds[name];
        for (const Json& f : v.arr)
            files.push_back(f.str());
    });
    members("music", [&](const std::string& role, const Json& v) {
        out.music[role] = v.str();
    });
    members("voices", [&](const std::string& id, const Json& v) {
        out.voices[id] = v.str();
    });
    members("spoken", [&](const std::string& spokenText, const Json& v) {
        out.spoken[spokenText] = v.str();
    });
    members("hints", [&](const std::string& id, const Json& v) {
        out.hints[id] = v.str();
    });
    out.intro = text(a, "intro");
    members("say", [&](const std::string& event, const Json& v) {
        std::vector<std::string>& ids = out.say[event];
        if (v.type == Json::Type::Array)
            for (const Json& id : v.arr)
                ids.push_back(id.str());
        else
            ids.push_back(v.str());
    });
    members("absorb", [&](const std::string& family, const Json& v) {
        out.absorb[family] = float(v.num(-1));
    });
    if (const Json* s = a.find("shore")) {
        out.shore.sound = text(*s, "sound");
        out.shore.nearDist = number(*s, "near", out.shore.nearDist);
        out.shore.farDist = number(*s, "far", out.shore.farDist);
        out.shore.gain = number(*s, "gain", out.shore.gain);
    }
    if (const Json* w = a.find("wind")) {
        out.wind.sound = text(*w, "sound");
        out.wind.gain = number(*w, "gain", out.wind.gain);
        out.wind.highGain = number(*w, "highGain", out.wind.highGain);
        out.wind.high = number(*w, "high", out.wind.high);
    }
    for (const Json& o : list(a, "emitters")) {
        EmitterDef e;
        e.sound = text(o, "sound");
        e.layer = text(o, "layer");
        const bool point = vec3Of(o, "pos", e.pos);
        if (!e.layer.empty() == point)
            e.layer = "?"; // refused by the check: exactly one of the two
        e.loop = flagOf(o, "loop", false);
        const std::vector<Json>& every = list(o, "every");
        if (every.size() == 2) {
            e.everyMin = float(every[0].num(0));
            e.everyMax = float(every[1].num(0));
        }
        e.nearDist = number(o, "near", e.nearDist);
        e.farDist = number(o, "far", e.farDist);
        e.gain = number(o, "gain", e.gain);
        e.when = text(o, "when");
        out.emitters.push_back(std::move(e));
    }
}

bool insideScenery(const std::string& file)
{
    return !file.empty() && file.front() != '/' && file.find("..") == std::string::npos;
}

bool checkAudio(const GameData& d, const std::set<std::string>& flags, std::string& err)
{
    const AudioDef& a = d.audio;
    for (const auto& [name, files] : a.sounds) {
        if (files.empty() || !std::all_of(files.begin(), files.end(), insideScenery)) {
            err = "audio: sound '" + name + "' needs files inside the scenery folder";
            return false;
        }
    }
    for (const auto& [role, file] : a.music) {
        if ((role != "title" && role != "explore" && role != "win") ||
            !insideScenery(file)) {
            err = "audio: music '" + role + "' (use title, explore or win; a file inside "
                  "the scenery folder)";
            return false;
        }
    }
    for (const auto& [id, file] : a.voices) {
        if (!insideScenery(file)) {
            err = "audio: voice '" + id + "' needs a file inside the scenery folder";
            return false;
        }
    }
    const auto line = [&](const std::string& id, const std::string& owner) {
        if (id.empty() || a.voices.count(id))
            return true;
        err = "'" + owner + "': unknown voice '" + id + "'";
        return false;
    };
    for (const auto& [spokenText, id] : a.spoken) {
        if (spokenText.empty()) {
            err = "audio: spoken text must not be empty";
            return false;
        }
        if (id.empty()) {
            err = "audio: spoken text needs a voice id";
            return false;
        }
        if (!line(id, "spoken text"))
            return false;
    }
    for (const auto& [id, hint] : a.hints)
        if (!line(id, "audio hints"))
            return false;
    if (!line(a.intro, "audio intro"))
        return false;
    for (const auto& [family, share] : a.absorb)
        if (!(share >= 0.f && share <= 1.f) ||
            std::none_of(d.surfaces.begin(), d.surfaces.end(),
                         [&, name = family](const SurfaceDef& s) { return s.sound == name; })) {
            err = "audio: absorb '" + family + "' needs a value of 0 to 1 and a surface of that sound";
            return false;
        }
    for (const auto& [event, ids] : a.say) {
        if (ids.empty()) {
            err = "audio: 'say' event '" + event + "' needs at least one line";
            return false;
        }
        for (const std::string& id : ids)
            if (id.empty() || !line(id, "say " + event))
                return false;
    }
    for (const ItemDef& i : d.items)
        for (const Effect& e : i.effects)
            if (e.kind == Effect::Kind::Voice && !line(e.arg, i.id))
                return false;
    if (!line(d.needs.thirstVoice, "needs") || !line(d.needs.hungerVoice, "needs") ||
        !line(d.well.voice, "well") || !line(d.well.missingVoice, "well"))
        return false;
    for (const InteractDef& i : d.interactables) {
        if (!line(i.missingVoice, i.id))
            return false;
        for (const std::string& v : i.tells.voice)
            if (!line(v, i.id))
                return false;
        for (const Effect& e : i.effects)
            if (e.kind == Effect::Kind::Voice && !line(e.arg, i.id))
                return false;
    }
    for (const MomentDef& m : d.moments)
        for (const Effect& e : m.effects)
            if (e.kind == Effect::Kind::Voice && !line(e.arg, m.id))
                return false;
    const std::vector<std::string> synth = vf::audio::soundNames();
    const auto known = [&](const std::string& sound) {
        return a.sounds.count(sound) || std::find(synth.begin(), synth.end(), sound) != synth.end();
    };
    if (const ShoreDef& s = a.shore; !s.sound.empty()) {
        if (!known(s.sound))
            err = "audio: 'shore' has the unknown sound '" + s.sound + "'";
        else if (!(s.nearDist >= 0.f && s.farDist > s.nearDist && s.gain >= 0.f))
            err = "audio: 'shore': \"far\" must exceed \"near\", \"gain\" must not be negative";
        if (!err.empty())
            return false;
    }
    if (const WindDef& w = a.wind; !w.sound.empty()) {
        if (!known(w.sound))
            err = "audio: 'wind' has the unknown sound '" + w.sound + "'";
        else if (!(w.gain >= 0.f && w.highGain >= 0.f && w.high > 0.f))
            err = "audio: 'wind': the gains must not be negative, \"high\" must be above 0";
        if (!err.empty())
            return false;
    }
    for (const EmitterDef& e : a.emitters) {
        const std::string who =
            "emitter '" + (e.layer.empty() || e.layer == "?" ? e.sound : e.layer) + "'";
        if (e.layer == "?") {
            err = who + ": needs either a layer or a pos";
        } else if (!known(e.sound)) {
            err = who + ": unknown sound '" + e.sound + "'";
        } else if (!e.loop && !(e.everyMin > 0.f && e.everyMax >= e.everyMin)) {
            err = who + ": needs \"loop\": true or \"every\": [min, max] seconds";
        } else if (!(e.nearDist >= 0.f && e.farDist > e.nearDist && e.gain >= 0.f)) {
            err = who + ": \"far\" must exceed \"near\", \"gain\" must not be negative";
        } else if (!e.when.empty() && !flags.count(e.when)) {
            err = who + " waits for unknown flag '" + e.when + "'";
        } else {
            continue;
        }
        return false;
    }
    return true;
}

// A non-empty, unique id for every entry of one category.
template <class T>
bool uniqueIds(const std::vector<T>& v, const char* what, std::string& err)
{
    std::set<std::string> seen;
    for (const T& e : v) {
        if (e.id.empty() || !seen.insert(e.id).second) {
            err = std::string(what) + ": missing or duplicate id '" + e.id + "'";
            return false;
        }
    }
    return true;
}

// "HH:MM" -> hours; -1 for anything else.
float timeOfDay(const std::string& s)
{
    int h = -1, m = -1;
    char extra = 0;
    if (std::sscanf(s.c_str(), "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 ||
        m < 0 || m > 59)
        return -1.f;
    return float(h) + float(m) / 60.f;
}

// The pit ("fire") and the kitchen stove ("stove") share one shape.
bool parseOuthouse(const Json& o, OuthouseDef& h, std::string& err)
{
    h.enabled = true;
    h.mission = text(o, "mission"), h.wanted = text(o, "wanted"), h.asks = text(o, "asks");
    h.after = strings(o, "after");
    if (const Json* v = o.find("ground"); v && v->type == Json::Type::Array) {
        h.ground.clear();
        for (const Json& m : v->arr)
            h.ground.push_back(int(m.num(-1)));
    }
    h.depth = number(o, "depth", h.depth), h.half = number(o, "half", h.half);
    h.back = number(o, "back", h.back), h.slope = number(o, "slope", h.slope);
    for (const Json& p : list(o, "off")) {
        OuthouseDef::Off off;
        if (const Json* at = p.find("at"); at && at->type == Json::Type::Array && at->arr.size() == 2)
            off.at = { float(at->arr[0].num(0)), float(at->arr[1].num(0)) };
        off.radius = number(p, "radius", 0.f), off.says = text(p, "says");
        h.off.push_back(std::move(off));
    }
    h.sand = text(o, "sand"), h.steep = text(o, "steep"), h.cramped = text(o, "cramped"), h.well = text(o, "well");
    const auto part = [](const Json& p, OuthouseDef::Part& out) {
        out.file = text(p, "file"), out.says = text(p, "says"), out.hers = text(p, "hers");
        if (const Json* t = p.find("tied"))
            out.tied = t->boolean(false);
        return !out.file.empty() && vec3Of(p, "at", out.at);
    };
    bool good = true;
    for (const Json& p : list(o, "stages"))
        good = part(p, h.stages.emplace_back()) && good;
    if (const Json* d = o.find("door"); d && d->type == Json::Type::Object) {
        good = part(*d, h.door) && good;
        h.swing = number(*d, "swing", h.swing);
        if (const Json* at = d->find("hinge"); at && at->type == Json::Type::Array && at->arr.size() == 2)
            h.hinge = { float(at->arr[0].num(0)), float(at->arr[1].num(0)) };
    } else
        good = false;
    h.good = text(o, "good"), h.deeper = text(o, "deeper"), h.shortLogs = text(o, "shortLogs"), h.thanks = text(o, "thanks");
    h.needs = strings(o, "needs"), h.missing = text(o, "missing", "Something is missing.");
    if (const Json* each = o.find("missingEach"); each && each->type == Json::Type::Object)
        for (const std::string& n : h.needs)
            if (const std::string words = text(*each, n.c_str()); !words.empty())
                h.missingEach[n] = words;
    h.hammer = text(o, "hammer"), h.blows = int(number(o, "blows", float(h.blows)));
    h.herWork = text(o, "herWork");
    h.action = text(o, "action"), h.stays = number(o, "stays", h.stays), h.waits = text(o, "waits");
    h.occupied = strings(o, "occupied"), h.barges = strings(o, "barges"), h.again = strings(o, "again");
    if (!good || h.stages.empty() || h.wanted.empty() || h.mission.empty() || !(h.depth > 0.f && h.half > 0.f && h.stays > 0.f)) {
        err = "\"outhouse\": needs \"mission\", \"wanted\", \"stages\" and a \"door\" with \"file\" and \"at\", and sizes over 0";
        return false;
    }
    return true;
}

bool parseAnimals(const Json& o, AnimalsDef& a, std::string& err)
{
    a.enabled = true;
    for (const Json& p : list(o, "all")) {
        AnimalDef one { text(p, "layer"), text(p, "name"), false };
        if (const Json* m = p.find("milk"))
            one.milk = m->boolean(false);
        one.of = text(p, "of");
        if (const Json* u = p.find("udder"); u && u->type == Json::Type::Array && u->arr.size() == 2)
            one.udder = { float(u->arr[0].n), float(u->arr[1].n) };
        if (one.milk && !(one.udder.x > 0.f)) {
            err = "\"animals\": " + one.layer + " has milk and needs an \"udder\"";
            return false;
        }
        if (one.layer.empty() || one.name.empty()) {
            err = "\"animals\": each needs a \"layer\" and a \"name\"";
            return false;
        }
        a.all.push_back(std::move(one));
    }
    a.hayRadius = number(o, "hayRadius", a.hayRadius), a.carry = int(number(o, "carry", float(a.carry)));
    a.perHay = number(o, "perHay", a.perHay), a.perStroke = number(o, "perStroke", a.perStroke), a.shy = number(o, "shy", a.shy);
    a.strokeHours = number(o, "strokeHours", a.strokeHours), a.hungryHours = number(o, "hungryHours", a.hungryHours);
    a.milkHours = number(o, "milkHours", a.milkHours);
    a.milkWater = number(o, "milkWater", a.milkWater), a.milkFood = number(o, "milkFood", a.milkFood);
    a.milkAction = text(o, "milkAction");
    a.drinkEvery = number(o, "drinkEvery", a.drinkEvery), a.drinkSeconds = number(o, "drinkSeconds", a.drinkSeconds);
    a.drinkBow = number(o, "drinkBow", a.drinkBow);
    a.wooSeconds = number(o, "wooSeconds", a.wooSeconds), a.wooLines = strings(o, "wooLines"), a.wooDone = text(o, "wooDone");
    a.milkNeeds = strings(o, "milkNeeds"), a.hayHeld = text(o, "hayHeld");
    for (const auto& [key, words] : std::initializer_list<std::pair<const char*, std::string*>> {
             { "takeHay", &a.takeHay }, { "hayTaken", &a.hayTaken }, { "hayFull", &a.hayFull }, { "stroke", &a.stroke },
             { "stroked", &a.stroked }, { "shies", &a.shies }, { "feed", &a.feed }, { "fed", &a.fed }, { "sated", &a.sated },
             { "tame", &a.tame }, { "milk", &a.milk }, { "milked", &a.milked }, { "dry", &a.dry }, { "milkMissing", &a.milkMissing }, { "milkAlone", &a.milkAlone } })
        *words = text(o, key);
    if (const Json* s = o.find("lesson"); s && s->type == Json::Type::Object) {
        AnimalsDef::Lesson& l = a.lesson;
        for (const Json& p : list(*s, "steps")) {
            AnimalsDef::Lesson::Step one { text(p, "line"), text(p, "hands", "milk"), false, number(p, "seconds", 3.f) };
            if (const Json* him = p.find("toHim"))
                one.toHim = him->boolean(false);
            if (one.line.empty() || std::find(kMilkHands.begin(), kMilkHands.end(), one.hands) == kMilkHands.end()) {
                err = "\"animals\": a step of the \"lesson\" needs a \"line\" and hands she knows, not \"" + one.hands + "\"";
                return false;
            }
            l.steps.push_back(std::move(one));
        }
        l.flag = text(*s, "flag"), l.near = number(*s, "near", l.near);
        l.hisSeconds = number(*s, "hisSeconds", l.hisSeconds), l.last = number(*s, "last", l.last);
        l.done = text(*s, "done"), l.shy = text(*s, "shy"), l.attempt = text(*s, "attempt");
        l.tried = text(*s, "tried"), l.alone = text(*s, "alone");
        if (l.flag.empty() || l.steps.empty()) {
            err = "\"animals\": \"lesson\" needs a \"flag\" and \"steps\"";
            return false;
        }
    }
    if (const Json* s = o.find("stray"); s && s->type == Json::Type::Object) {
        AnimalsDef::Stray& w = a.stray;
        w.layer = text(*s, "layer"), w.after = strings(*s, "after");
        w.radius = number(*s, "radius", w.radius), w.nights = int(number(*s, "nights", float(w.nights)));
        w.asks = text(*s, "asks"), w.found = text(*s, "found"), w.needs = text(*s, "needs");
        w.back = text(*s, "back"), w.thanks = text(*s, "thanks");
        const Json* home = s->find("home");
        const bool placed = home && home->type == Json::Type::Array && home->arr.size() == 2;
        if (!a.find(w.layer) || !vec3Of(*s, "at", w.at) || !placed) {
            err = "\"animals\": \"stray\" needs the \"layer\" of one of them, \"at\" and \"home\"";
            return false;
        }
        w.home = { float(home->arr[0].num(0)), float(home->arr[1].num(0)) };
    }
    if (a.all.empty() || !vec3Of(o, "hay", a.hay) || a.carry < 1 || !(a.perHay > 0.f && a.perStroke > 0.f)) {
        err = "\"animals\": needs \"all\", the place of the \"hay\", and carry, perHay and perStroke over 0";
        return false;
    }
    return true;
}

bool parseFire(const Json& f, const char* name, FireDef& fire, std::string& err)
{
    const std::string owner = std::string("\"") + name + "\": ";
    fire.enabled = true;
    if (!vec3Of(f, "pos", fire.pos)) {
        err = owner + "missing pos";
        return false;
    }
    fire.radius = number(f, "radius", fire.radius);
    fire.seatY = number(f, "seatY", 0.f);
    fire.seatTop = number(f, "seatTop", 0.f);
    fire.drySeconds = number(f, "drySeconds", 0.f);
    fire.dryMessage = text(f, "dryMessage");
    if (const auto& dir = list(f, "seatDir"); dir.size() == 2) {
        const glm::vec2 v(float(dir[0].n), float(dir[1].n));
        if (glm::length(v) > 1e-3f)
            fire.seatDir = glm::normalize(v);
    }
    fire.logs = int(number(f, "logs", float(fire.logs)));
    fire.burnMinutes = number(f, "burnMinutes", fire.burnMinutes);
    fire.notNow = text(f, "notNow");
    fire.about = strings(f, "about");
    fire.needs = strings(f, "needs");
    fire.missing = text(f, "missing", "Something is missing.");
    fire.region = text(f, "region");
    if (const Json* fl = f.find("flame")) {
        fire.flame = text(*fl, "file");
        if (!fire.flame.empty() && !vec3Of(*fl, "pos", fire.flamePos)) {
            err = owner + "flame needs file and pos";
            return false;
        }
    }
    if (const Json* sm = f.find("smoke")) {
        fire.smoke = text(*sm, "file");
        if (fire.smoke.empty() || !vec3Of(*sm, "pos", fire.smokePos)) {
            err = owner + "smoke needs file and pos";
            return false;
        }
    }
    if (const Json* p = f.find("pot")) {
        FireDef::Pot& pot = fire.pot;
        pot.needs = text(*p, "needs");
        pot.model = text(*p, "model");
        pot.full = text(*p, "full");
        pot.flame = text(*p, "flame");
        pot.steam = text(*p, "steam");
        pot.prompt = text(*p, "prompt", pot.prompt);
        pot.message = text(*p, "message");
        if (pot.needs.empty() || pot.model.empty() || pot.full.empty() ||
            !vec3Of(*p, "pos", pot.pos) ||
            (!pot.steam.empty() && !vec3Of(*p, "steamPos", pot.steamPos))) {
            err = owner + "pot needs \"needs\", \"model\", \"full\", \"pos\" and a \"steamPos\" for its steam";
            return false;
        }
    }
    if (const Json* r = f.find("roast")) {
        FireDef::Roast& roast = fire.roast;
        roast.needs = strings(*r, "needs");
        roast.missing = text(*r, "missing");
        roast.message = text(*r, "message");
        roast.raw = text(*r, "raw");
        roast.done = text(*r, "done", roast.raw);
        roast.seconds = number(*r, "seconds", roast.seconds);
        roast.offer = text(*r, "offer");
        roast.thanks = strings(*r, "thanks");
        if (roast.raw.empty() || roast.seconds <= 0.f) {
            err = owner + "roast needs \"raw\" and \"seconds\" above 0";
            return false;
        }
        if (const Json* give = r->find("give")) {
            roast.cob = text(*give, "cob");
            roast.bitten = text(*give, "bitten", roast.cob);
            roast.stick = text(*give, "stick");
            roast.length = number(*give, "length", 0.f);
            roast.fist = text(*give, "fist");
            if (roast.cob.empty() || roast.stick.empty() || roast.length <= 0.f) {
                err = owner + "roast give needs \"cob\", \"stick\" and \"length\" above 0";
                return false;
            }
        }
    }
    fire.door = text(f, "door");
    if (const Json* g = f.find("glow")) {
        if (!vec3Of(*g, "pos", fire.glow)) {
            err = owner + "glow needs pos";
            return false;
        }
        fire.glowRadius = number(*g, "radius", 3.f);
    }
    if (fire.logs < 1 || !(fire.burnMinutes > 0.f) || !(fire.radius > 0.f)) {
        err = owner + "logs of at least 1, burnMinutes and radius above zero";
        return false;
    }
    return true;
}

// [LEAST, MOST] seconds; an absent key keeps what is there.
bool spanOf(const Json& o, const char* key, glm::vec2& out)
{
    const Json* v = o.find(key);
    if (!v)
        return true;
    if (v->type != Json::Type::Array || v->arr.size() != 2)
        return false;
    out = { float(v->arr[0].num(-1)), float(v->arr[1].num(-1)) };
    return out.x >= 0.f && out.x <= out.y;
}

// Sophia's own will (game.json sophia.will).
bool parseWill(const Json& o, SophWillDef& will, std::string& err)
{
    will.enabled = true;
    will.you = text(o, "you");
    for (const Json& t : list(o, "tastes")) {
        SophTasteDef d { text(t, "id"), text(t, "text"), strings(t, "about"), text(t, "until"), text(t, "then") };
        if (d.id.empty() || d.text.empty() || d.about.empty() || d.until.empty() != d.then.empty()) {
            err = "sophia will: taste '" + d.id + "' needs text and about, and `then` goes with `until`";
            return false;
        }
        will.tastes.push_back(std::move(d));
    }
    for (const Json& f : list(o, "first")) {
        SophFirstDef d { text(f, "state"), number(f, "at", 0.15f), strings(f, "go"), strings(f, "work") };
        if (d.state.empty() || d.at <= 0.f || d.at > 1.f || d.go.empty() || d.work.empty()) {
            err = "sophia will: first '" + d.state + "' needs at (over 0, at most 1), go and work";
            return false;
        }
        will.first.push_back(std::move(d));
    }
    will.stands = strings(o, "stands");
    will.yields = strings(o, "yields");
    will.now = strings(o, "now");
    if (!will.first.empty() && (will.stands.empty() || will.yields.empty() || will.now.empty())) {
        err = "sophia will: first needs stands, yields and now";
        return false;
    }
    will.reasons = strings(o, "reasons");
    will.noReasons = strings(o, "noReasons");
    will.urgent = strings(o, "urgent");
    will.later = strings(o, "later");
    if (const Json* q = o.find("quarrel")) {
        SophQuarrelDef& d = will.quarrel;
        d.settles = strings(*q, "settles");
        d.made = text(*q, "made");
        d.tell = text(*q, "tell");
        d.sore = text(*q, "sore");
        d.raises = strings(*q, "raises");
        d.after = strings(*q, "after");
        d.raiseMinutes = number(*q, "raiseMinutes", d.raiseMinutes);
        if (d.settles.empty() || d.raises.empty() || d.after.empty() || d.raiseMinutes <= 0.f) {
            err = "sophia will: quarrel needs settles, raises, after and raiseMinutes above 0";
            return false;
        }
    }
    return true;
}

// The time she takes (game.json sophia.timing).
bool parseTiming(const Json& o, SophTimingDef& t, std::string& err)
{
    t.enabled = true;
    bool good = spanOf(o, "between", t.between);
    if (const Json* think = o.find("think")) {
        good = good && spanOf(*think, "brief", t.brief) && spanOf(*think, "plain", t.plain) && spanOf(*think, "deep", t.deep);
        t.deepWords = strings(*think, "deepWords");
    }
    if (const Json* h = o.find("hesitate")) {
        good = good && spanOf(*h, "seconds", t.hesitate);
        t.personal = strings(*h, "words");
        t.personalFeels = strings(*h, "feels");
    }
    if (const Json* s = o.find("silence")) {
        good = good && spanOf(*s, "seconds", t.silence);
        t.silenceChance = number(*s, "chance", 0.f);
        t.silenceNeeds = strings(*s, "needs");
        t.silenceYou = text(*s, "you");
    }
    if (const Json* b = o.find("breaks")) {
        t.leaves = number(*b, "leaves", 0.f);
        t.left = strings(*b, "left");
        good = good && t.leaves > 2.f && !t.left.empty();
    }
    if (const Json* s = o.find("slips")) {
        t.slipChance = number(*s, "chance", 0.f);
        t.slipMinutes = number(*s, "againMinutes", t.slipMinutes);
        for (const Json& k : list(*s, "kinds")) {
            t.slips.push_back({ text(k, "id"), text(k, "from"), text(k, "you") });
            good = good && !t.slips.back().id.empty() && !t.slips.back().you.empty();
        }
    }
    if (const Json* w = o.find("own")) {
        t.ownMost = int(number(*w, "most", float(t.ownMost)));
        t.ownSeconds = number(*w, "seconds", t.ownSeconds);
        t.ownSeated = number(*w, "seated", t.ownSeated);
        t.ignored = text(*w, "ignored");
    }
    good = good && t.ownMost >= 1 && t.ownSeconds > 0.f && t.ownSeated > 0.f && t.slipMinutes >= 0.f &&
           std::min(t.silenceChance, t.slipChance) >= 0.f && std::max(t.silenceChance, t.slipChance) <= 1.f;
    if (!good)
        err = "sophia timing: spans are [LEAST, MOST] seconds, a chance is from 0 to 1, breaks need leaves (over 2 m) "
              "and left, a slip an id and what it is (you), and own at least 1 thing and more than 0 seconds";
    return good;
}

bool crossCheck(const GameData& d, std::string& err)
{
    if (d.clock.enabled && (d.clock.start < 0.f || d.clock.stop < d.clock.start ||
                            d.clock.nightAt < d.clock.stop ||
                            !(d.clock.secondsPerMinute > 0.f))) {
        err = "clock: needs \"start\" and \"stop\" as HH:MM (stop later) and "
              "\"secondsPerMinute\" above zero";
        return false;
    }
    if (d.clock.enabled && d.clock.morning > d.clock.stop) {
        err = "clock: \"morning\" must be before \"stop\"";
        return false;
    }
    if (!uniqueIds(d.props, "props", err) || !uniqueIds(d.items, "items", err) ||
        !uniqueIds(d.interactables, "interactables", err) ||
        !uniqueIds(d.regions, "regions", err) || !uniqueIds(d.moments, "moments", err))
        return false;
    for (const MomentDef& m : d.moments) {
        if (d.interactable(m.id)) { // both would set the same "done:" flag
            err = "moment '" + m.id + "': an interactable has that id";
            return false;
        }
        if (!glm::all(glm::lessThan(m.min, m.max))) {
            err = "moment '" + m.id + "': its box needs min below max";
            return false;
        }
    }
    {
        std::set<std::string> groups;
        for (const DoorLockDef& l : d.doorLocks)
            if (!groups.insert(l.group).second) {
                err = "doorLocks: duplicate group '" + l.group + "'";
                return false;
            }
    }
    for (const PropDef& p : d.props) {
        if (p.file.empty() || p.file.front() == '/' || p.file.find("..") != std::string::npos) {
            err = "prop '" + p.id + "': file must be a path inside the scenery folder";
            return false;
        }
        if (!(p.scale > 0.f)) {
            err = "prop '" + p.id + "': scale must be above zero";
            return false;
        }
    }
    std::set<std::string> usedProps;
    for (const ItemDef& i : d.items) {
        if (!d.prop(i.prop) || !usedProps.insert(i.prop).second) {
            err = "item '" + i.id + "': unknown or already used prop '" + i.prop + "'";
            return false;
        }
    }
    for (const SurfaceDef& s : d.surfaces) {
        if (s.mat < 0) {
            err = "surface '" + s.name + "': material id out of range";
            return false;
        }
    }
    for (const RegionDef& r : d.regions) {
        if (r.lit < 0 || r.unlit < 0 || r.lit == r.unlit || r.min.x > r.max.x ||
            r.min.y > r.max.y || r.min.z > r.max.z) {
            err = "region '" + r.id + "': bad box or material ids";
            return false;
        }
    }
    for (const MarkDef& m : d.marks) {
        if (m.mat < 0 || !(m.half > 0.f)) {
            err = "marks: bad material or size";
            return false;
        }
    }
    if (d.chop.enabled) {
        const bool granted = std::any_of(d.items.begin(), d.items.end(), [&](const ItemDef& i) {
            return std::find(i.grants.begin(), i.grants.end(), d.chop.ability) != i.grants.end();
        });
        if (!granted) {
            err = "\"chop\": no item grants the ability '" + d.chop.ability + "'";
            return false;
        }
    }
    if (d.fire.enabled && !d.region(d.fire.region)) {
        err = "\"fire\": unknown region '" + d.fire.region + "'";
        return false;
    }
    if (d.stove.enabled && !d.stove.region.empty() && !d.region(d.stove.region)) {
        err = "\"stove\": unknown region '" + d.stove.region + "'";
        return false;
    }
    for (const ItemDef& i : d.items) {
        if (i.cook && (!i.meal || !d.fire.enabled)) {
            err = "item '" + i.id + "': \"cook\" needs \"meal\" and a \"fire\" block";
            return false;
        }
    }
    for (const ItemDef& i : d.items) {
        if (i.tool.empty())
            continue;
        if (std::find(i.grants.begin(), i.grants.end(), i.tool) == i.grants.end()) {
            err = "item '" + i.id + "': tool '" + i.tool + "' is not an ability the item grants";
            return false;
        }
        if (!i.held.empty() && (i.held.front() == '/' || i.held.find("..") != std::string::npos)) {
            err = "item '" + i.id + "': \"held\" must be a file inside the scenery folder";
            return false;
        }
    }
    for (const SophActionDef& a : d.sophiaActions) {
        if (!a.uses.empty() && !(d.item(a.uses) && !d.item(a.uses)->tool.empty())) {
            err = "sophia action '" + a.id + "': uses '" + a.uses + "', which is no tool of the game";
            return false;
        }
        if (a.chops() && d.chop.blockAt(a.face) < 0) {
            err = "sophia action '" + a.id + "': fetched logs are split at a block of \"chop\": face must be one";
            return false;
        }
        if (!a.dressItem.empty() && ((!a.intoWater() && a.sun.towel.empty()) || !d.item(a.dressItem))) {
            err = "sophia action '" + a.id + "': dressItem '" + a.dressItem +
                  "' needs a swim, a dive or a sun, and an item of the game";
            return false;
        }
        if (!a.sun.towel.empty() && (a.dressItem.empty() || !a.hasSpot || !(a.sun.minutes > 0.f))) {
            err = "sophia action '" + a.id + "': sun needs a spot, a dressItem and minutes";
            return false;
        }
        for (const std::string& p : { a.sun.towel, a.sun.hisTowel, a.sun.clothes })
            if (!p.empty() && !d.prop(p)) {
                err = "sophia action '" + a.id + "': sun '" + p + "' is no prop of the game";
                return false;
            }
        if (!a.dressShow.empty() && !d.prop(a.dressShow)) {
            err = "sophia action '" + a.id + "': dressShow '" + a.dressShow + "' is no prop of the game";
            return false;
        }
    }
    for (const SophWorkDef& w : d.sophiaWork)
        if (!w.uses.empty() && !d.item(w.uses)) {
            err = "sophia work '" + w.id + "': uses unknown item '" + w.uses + "'";
            return false;
        }
    // Flags a requirement or objective may wait for: pickups, finished
    // interactions and anything some effect sets.
    std::set<std::string> flags;
    for (const ItemDef& i : d.items) {
        flags.insert("item:" + i.id);
        for (const Effect& e : i.effects)
            if (e.kind == Effect::Kind::Flag)
                flags.insert(e.arg);
    }
    for (const InteractDef& i : d.interactables) {
        flags.insert("done:" + i.id);
        for (const Effect& e : i.effects)
            if (e.kind == Effect::Kind::Flag)
                flags.insert(e.arg);
    }
    for (const MomentDef& m : d.moments) {
        flags.insert("done:" + m.id);
        for (const Effect& e : m.effects)
            if (e.kind == Effect::Kind::Flag)
                flags.insert(e.arg);
    }
    // ...and the ones the survival rules set themselves (game_state.cpp)
    if (d.well.enabled)
        flags.insert({ "done:wellsite", "done:well", "done:drink" });
    if (d.outhouse.enabled)
        flags.insert({ d.outhouse.wanted, "done:outhouse_pit", "done:outhouse" });
    if (!d.animals.stray.layer.empty())
        flags.insert({ "stray:gone", "stray:found", "stray:told", "done:stray" });
    if (d.rain.enabled)
        flags.insert({ "rain:empty", "rain:last", "water:none" });
    if (!d.quarry.mats.empty())
        flags.insert("done:stones");
    if (d.chop.enabled)
        flags.insert("done:wood");
    for (const FireDef* f : { &d.fire, &d.stove })
        if (f->enabled) {
            flags.insert({ "done:" + f->flag, f->flag + ":lit" });
            if (!f->door.empty())
                flags.insert(f->flag + ":shut");
            if (!f->pot.needs.empty())
                flags.insert({ "pot:hung", "pot:boils", "pot:ready" });
        }
    // ingredients: "have:<kind>" while enough are carried for the recipe
    for (const ItemDef& i : d.items)
        if (!i.ingredient.empty())
            flags.insert("have:" + i.ingredient);
    for (const RecipeDef& r : d.recipes) {
        flags.insert("done:" + r.flag);
        if (!r.leaves.empty())
            flags.insert(r.leaves);
    }
    for (const RecipeDef& r : d.recipes) {
        for (const auto& [kind, n] : r.needs) {
            const bool known = std::any_of(d.items.begin(), d.items.end(), [&](const ItemDef& i) {
                return i.ingredient == kind;
            });
            if (!known || n < 1) {
                err = "recipe '" + r.name + "': no item is an ingredient of kind '" + kind + "'";
                return false;
            }
        }
        for (const std::string& f : r.with)
            if (!flags.count(f)) {
                err = "recipe '" + r.name + "' is cooked with unknown flag '" + f + "'";
                return false;
            }
    }
    for (const DoorLockDef& l : d.doorLocks) {
        for (const std::string& f : l.needs)
            if (!flags.count(f)) {
                err = "doorLocks: group '" + l.group + "' waits for unknown flag '" + f + "'";
                return false;
            }
        if (!l.flag.empty())
            flags.insert(l.flag); // set by the app on the first opening
    }
    if (d.sophiaDive.enabled)
        flags.insert({ "dive:asked", "dive:course" }); // she has asked for her course; he has agreed
    for (const DiveLessonDef& l : d.sophiaDive.lessons)
        flags.insert(l.flag);
    for (const MissionDef& m : d.missions)
        for (const std::string& f : { m.unlock, m.done })
            if (!f.empty() && !flags.count(f)) {
                err = "mission '" + m.id + "' waits for unknown flag '" + f + "'";
                return false;
            }
    if (!d.rain.mission.empty() && !d.mission(d.rain.mission)) {
        err = "rainBarrel: unknown mission '" + d.rain.mission + "'";
        return false;
    }
    for (const ObjectiveDef& o : d.objectives)
        if (!d.missions.empty() && !d.mission(o.mission)) {
            err = "objective '" + o.text + "' belongs to unknown mission '" + o.mission + "'";
            return false;
        }
    for (const ItemDef& i : d.items)
        if (i.meal)
            flags.insert({ "done:picked", "done:eat" });
    if (d.sophiaBag.enabled)
        flags.insert(d.sophiaBag.flag);
    for (const SophHeartDef::Moment& m : d.sophiaHeart.moments)
        flags.insert("said:heart_" + m.id);
    for (const SophActionDef& act : d.sophiaActions)
        if (!act.visit.empty())
            flags.insert(act.sets);
    if (!d.sophiaHeart.grudge.empty())
        flags.insert("fire:lit"); // (kept by the state)
    if (!d.sophiaAffinity.empty())
        flags.insert({ "love:warm", "love:close", "love:inlove",
                       "sophia_evening_ready", "care:firesit", "care:shared_meal" });
    if (!d.sophiaActions.empty()) // (kept up to date by the app every frame)
        flags.insert({ "sophia:desperate", "love:hug", "love:embrace", "together:fire", "trust:high",
                       "bed:together", // set by the app while she lies in the loft bed
                       "bed:naked", // ... and with him, while the two are in love
                       "bottle:hers", "sophia:asks_bottle", // who has the one bottle, and does she want it
                       "done:sophia_kiss", // for the first time
                       "sophia:beside", "love:beside", "clock:dusk", // is she with him, in love, is it evening
                       "sophia:bikini", // and while she wears her bikini for a swim
                       "beach:clothes", "beach:towel", "beach:his_towel" }); // what lies on the beach then
    for (const SophGiveDef& v : d.sophiaGive)
        if (!v.flag.empty())
            flags.insert(v.flag);
    const auto checkEffects = [&](const std::vector<Effect>& fx, const std::string& owner) {
        for (const Effect& e : fx) {
            if ((e.kind == Effect::Kind::Light || e.kind == Effect::Kind::Dark) && !d.region(e.arg)) {
                err = "'" + owner + "': unknown region '" + e.arg + "'";
                return false;
            }
            if (e.kind == Effect::Kind::Stage && e.arg != "kiss" && e.arg != "hug" &&
                e.arg != "arm" && e.arg != "stand") {
                err = "'" + owner + "': unknown staging '" + e.arg + "'";
                return false;
            }
            if (e.kind == Effect::Kind::Order &&
                std::none_of(d.sophiaActions.begin(), d.sophiaActions.end(),
                             [&](const SophActionDef& a) { return a.id == e.arg; })) {
                err = "'" + owner + "': no sophia action '" + e.arg + "' to order";
                return false;
            }
            if (!e.when.empty() && !flags.count(e.when)) {
                err = "'" + owner + "': effect waits for unknown flag '" + e.when + "'";
                return false;
            }
            if (!e.unless.empty() && !flags.count(e.unless)) {
                err = "'" + owner + "': effect excludes unknown flag '" + e.unless + "'";
                return false;
            }
        }
        return true;
    };
    for (const ItemDef& i : d.items)
        if (!checkEffects(i.effects, i.id))
            return false;
    for (const InteractDef& i : d.interactables) {
        if (!checkEffects(i.effects, i.id))
            return false;
        for (const std::string& f : i.needs) {
            if (!flags.count(f)) {
                err = "interactable '" + i.id + "' needs unknown flag '" + f + "'";
                return false;
            }
        }
        for (const auto& [f, words] : i.missingEach)
            if (std::find(i.needs.begin(), i.needs.end(), f) == i.needs.end()) {
                err = "interactable '" + i.id + "': missingEach names '" + f + "', not one of its needs";
                return false;
            }
    }
    for (const MomentDef& m : d.moments) {
        if (!checkEffects(m.effects, m.id))
            return false;
        for (const std::vector<std::string>* list : { &m.needs, &m.unless })
            for (const std::string& f : *list)
                if (!flags.count(f)) {
                    err = "moment '" + m.id + "' waits for unknown flag '" + f + "'";
                    return false;
                }
    }
    for (const SophWorkDef& w : d.sophiaWork) {
        if (!w.item.empty() && !d.item(w.item)) {
            err = "sophia work '" + w.id + "' grants unknown item '" + w.item + "'";
            return false;
        }
        if (!w.line.empty() && !d.audio.voices.count(w.line)) {
            err = "sophia work '" + w.id + "' speaks unknown voice '" + w.line + "'";
            return false;
        }
        for (const std::string& f : w.needs)
            if (!flags.count(f)) {
                err = "sophia work '" + w.id + "' needs unknown flag '" + f + "'";
                return false;
            }
    }
    if (d.sophiaBag.enabled)
        for (const std::string* id : { &d.sophiaBag.action, &d.sophiaBag.brushOf })
            if (!id->empty() && std::none_of(d.sophiaActions.begin(), d.sophiaActions.end(),
                                             [&](const SophActionDef& a) { return a.id == *id; })) {
                err = "sophia bag: no action '" + *id + "'";
                return false;
            }
    const auto knows = [&](const SophWhen& w, const std::string& owner) {
        for (const std::vector<std::string>* all : { &w.needs, &w.unless })
            for (const std::string& f : *all)
                if (!flags.count(f)) {
                    err = owner + ": unknown flag '" + f + "'";
                    return false;
                }
        return true;
    };
    for (const SophHeartDef::Stage& s : d.sophiaHeart.stages)
        if (!knows(s.when, "sophia heart: a stage"))
            return false;
    for (const SophHeartDef::Moment& m : d.sophiaHeart.moments) {
        if (!knows(m.when, "sophia heart moment '" + m.id + "'"))
            return false;
        if (!m.does.empty() && std::none_of(d.sophiaActions.begin(), d.sophiaActions.end(),
                                            [&](const SophActionDef& a) { return a.id == m.does; })) {
            err = "sophia heart moment '" + m.id + "': no action '" + m.does + "'";
            return false;
        }
    }
    if (!knows({ d.sophiaHeart.amends, {} }, "sophia heart grudge") ||
        (!d.sophiaHeart.grudge.empty() && !knows({ { d.sophiaHeart.grudge }, {} }, "sophia heart grudge")))
        return false;
    for (const SophActionDef& a : d.sophiaActions)
        for (const SophStopDef& s : a.visit) {
            if (!knows(s.when, "sophia action '" + a.id + "': its visit"))
                return false;
            for (const SophStopDef::Beat& b : s.beats) {
                if (!knows(b.when, "sophia action '" + a.id + "': its visit"))
                    return false;
                if (!b.sound.empty() && !d.audio.sounds.count(b.sound)) {
                    err = "sophia action '" + a.id + "': its visit plays unknown sound '" + b.sound + "'";
                    return false;
                }
            }
        }
    for (const SophGestureDef& g : d.sophiaGestures)
        if (!g.from.empty() && !flags.count(g.from)) {
            err = "sophia gesture '" + g.id + "': unknown flag '" + g.from + "'";
            return false;
        }
    for (const SophActionDef& a : d.sophiaActions)
        for (const auto& [state, flag] : a.eases)
            if (!d.sophiaBody.states.count(state) || (!flag.empty() && !flags.count(flag))) {
                err = "sophia action '" + a.id + "': eases '" + state +
                      "' (a state of sophia.body and a known flag, or \"\")";
                return false;
            }
    for (const SophActionDef& a : d.sophiaActions) {
        if (a.id.empty()) {
            err = "sophia action is missing an id";
            return false;
        }
        for (const std::string* next : { &a.then, &a.instead })
            if (!next->empty() && std::none_of(d.sophiaActions.begin(), d.sophiaActions.end(),
                                               [&](const SophActionDef& o) { return o.id == *next; })) {
                err = "sophia action '" + a.id + "': no action '" + *next + "'";
                return false;
            }
        if (a.gotoSpot && !a.hasSpot) {
            err = "sophia action '" + a.id + "': goto needs a spot";
            return false;
        }
        if (a.idleOk && !a.hasSpot) {
            err = "sophia action '" + a.id + "': idleOk needs a spot";
            return false;
        }
        if (a.holdSeconds < 0.f) {
            err = "sophia action '" + a.id + "': holdSeconds must not be negative";
            return false;
        }
        if (!sophiaConditionKnown(a.condition)) {
            err = "sophia action '" + a.id + "': unknown condition '" + a.condition + "'";
            return false;
        }
        for (const auto& [lo, hi] : a.hours) {
            if (!(lo >= 0.f && lo <= 24.f && hi >= 0.f && hi <= 24.f)) {
                err = "sophia action '" + a.id + "': hours must lie in 0..24";
                return false;
            }
            if (lo == hi) {
                err = "sophia action '" + a.id + "': an hours window with lo == hi is empty";
                return false;
            }
        }
        if (a.drive < 0.f) {
            err = "sophia action '" + a.id + "': drive must not be negative";
            return false;
        }
        for (const std::string& w : a.why)
            if (w.empty()) {
                err = "sophia action '" + a.id + "': empty why line";
                return false;
            }
    }
    for (const SophAffinityDef& a : d.sophiaAffinity)
        if (!flags.count(a.flag)) {
            err = "sophia affinity waits for unknown flag '" + a.flag + "'";
            return false;
        }
    for (const SophReactionDef& r : d.sophiaReactions) {
        if (r.id.empty()) {
            err = "sophia reaction is missing an id";
            return false;
        }
        for (const std::string& f : r.needs)
            if (!flags.count(f)) {
                err = "sophia reaction '" + r.id + "' needs unknown flag '" + f + "'";
                return false;
            }
        if (!(r.cooldown >= 0.f)) {
            err = "sophia reaction '" + r.id + "': cooldown must not be negative";
            return false;
        }
        for (const std::string& id : r.lines)
            if (id.empty() || !d.audio.voices.count(id)) {
                err = "sophia reaction '" + r.id + "': unknown voice '" + id + "'";
                return false;
            }
    }
    for (const SophTourDef& t : d.sophiaTours) {
        std::vector<const std::vector<std::string>*> asked { &t.needs, &t.unless };
        for (const SophTourDef::Stop& s : t.stops) {
            asked.push_back(&s.needs);
            asked.push_back(&s.unless);
        }
        for (const auto* names : asked)
            for (const std::string& f : *names)
                if (!flags.count(f)) {
                    err = "sophia tour '" + t.id + "' asks for unknown flag '" + f + "'";
                    return false;
                }
    }
    if (d.sophiaKiss.enabled) {
        for (const std::string& f : d.sophiaKiss.needs)
            if (!flags.count(f)) {
                err = "sophia kissInitiation needs unknown flag '" + f + "'";
                return false;
            }
        if (!(d.sophiaKiss.near > 0.f)) {
            err = "sophia kissInitiation: near must be above zero";
            return false;
        }
        const bool known = std::any_of(d.sophiaActions.begin(), d.sophiaActions.end(),
                                       [&](const SophActionDef& a) {
                                           return a.id == d.sophiaKiss.action;
                                       });
        if (!known) {
            err = "sophia kissInitiation: unknown action '" + d.sophiaKiss.action + "'";
            return false;
        }
        if (!d.sophiaKiss.voice.empty() && !d.audio.voices.count(d.sophiaKiss.voice)) {
            err = "sophia kissInitiation: unknown voice '" + d.sophiaKiss.voice + "'";
            return false;
        }
    }
    for (const std::vector<std::string>* needs : { &d.sophiaLeans.needs, &d.sophiaLeans.lapNeeds })
        for (const std::string& f : *needs)
            if (!flags.count(f)) {
                err = "sophia leans needs unknown flag '" + f + "'";
                return false;
            }
    for (const SophStoryDef& s : d.sophiaStory) {
        if (!flags.count(s.flag)) {
            err = "sophia story waits for unknown flag '" + s.flag + "'";
            return false;
        }
        if (s.text.empty()) {
            err = "sophia story: nothing is told of '" + s.flag + "'";
            return false;
        }
        for (const std::string& f : s.unless)
            if (!flags.count(f)) {
                err = "sophia story '" + s.flag + "' ends with unknown flag '" + f + "'";
                return false;
            }
        if (s.unseen.empty() != s.about.empty()) {
            err = "sophia story '" + s.flag + "': `unseen` and `about` go together";
            return false;
        }
    }
    for (const SophProjectDef& p : d.sophiaProjects) {
        bool good = !p.id.empty() && !p.what.empty() && !p.steps.empty();
        for (const std::string& id : p.steps)
            good = good && std::any_of(d.sophiaActions.begin(), d.sophiaActions.end(), [&](const SophActionDef& a) {
                       return a.id == id && a.hasSpot && !a.gotoSpot && !a.sets.empty();
                   });
        if (!good) {
            err = "sophia project '" + p.id + "': what it is, and steps that are jobs which set a flag";
            return false;
        }
    }
    for (const SophFirstDef& f : d.sophiaWill.first)
        if (!d.sophiaBody.states.count(f.state)) {
            err = "sophia will: first waits for the unknown state '" + f.state + "'";
            return false;
        }
    for (const SophTasteDef& t : d.sophiaWill.tastes)
        if (!t.until.empty() && !flags.count(t.until)) {
            err = "sophia will: taste '" + t.id + "' waits for unknown flag '" + t.until + "'";
            return false;
        }
    {
        std::vector<std::string> kinds = d.sophiaWill.quarrel.settles;
        if (!d.sophiaWill.quarrel.made.empty())
            kinds.push_back(d.sophiaWill.quarrel.made);
        for (const std::string& k : kinds)
            if (!d.sophiaChat.regard.kind(k)) {
                err = "sophia will: quarrel names the unknown kind of regard '" + k + "'";
                return false;
            }
    }
    for (const std::string& f : d.sophiaTiming.personalFeels)
        if (!d.sophiaFeelings.count(f)) {
            err = "sophia timing: unknown feeling '" + f + "'";
            return false;
        }
    {
        std::vector<std::string> needs = d.sophiaTiming.silenceNeeds;
        for (const SophSlipDef& s : d.sophiaTiming.slips)
            if (!s.from.empty())
                needs.push_back(s.from);
        for (const std::string& f : needs)
            if (!flags.count(f)) {
                err = "sophia timing waits for unknown flag '" + f + "'";
                return false;
            }
    }
    for (const SophMomentDef& m : d.sophiaMoments) {
        const std::string what = m.flag.empty() ? m.regard : m.flag;
        if (m.flag.empty() == m.regard.empty() || m.text.empty()) {
            err = "sophia moment '" + what + "': a flag or a kind of regard, and a text";
            return false;
        }
        if (!m.flag.empty() ? !flags.count(m.flag) : !d.sophiaChat.regard.kind(m.regard)) {
            err = "sophia moment waits for unknown '" + what + "'";
            return false;
        }
        if (!d.sophiaFeelings.count(m.feel)) {
            err = "sophia moment '" + what + "' has the unknown feeling '" + m.feel + "'";
            return false;
        }
    }
    for (const SophTopicDef& t : d.sophiaTopics)
        if (!d.interactable(t.id)) {
            err = "sophia topic '" + t.id + "' is not an interactable";
            return false;
        } else if (!t.his.empty() && (t.about.empty() || t.tell.empty())) {
            err = "sophia topic '" + t.id + "' is his to tell: it needs `about`, and `tell` for what she knows until then";
            return false;
        }
    for (const auto& [owner, needs] : { std::pair<const char*, const std::vector<std::string>*> {
                                            "well", &d.well.needs },
                                        { "fire", &d.fire.needs },
                                        { "stove", &d.stove.needs } })
        for (const std::string& f : *needs)
            if (!flags.count(f)) {
                err = std::string("\"") + owner + "\" needs unknown flag '" + f + "'";
                return false;
            }
    for (const MachineDef& m : d.machines) {
        if (m.layer.empty() || m.brokenFile.empty() || m.brokenFile.front() == '/' ||
            m.brokenFile.find("..") != std::string::npos) {
            err = "machine '" + m.layer + "': needs a layer and a brokenFile in the scenery";
            return false;
        }
        if (!flags.count(m.runsWhen)) {
            err = "machine '" + m.layer + "' waits for unknown flag '" + m.runsWhen + "'";
            return false;
        }
    }
    for (const VariantDef& v : d.variants) {
        if (v.layer.empty() || v.variant.empty()) {
            err = "variants: an entry needs a \"layer\" and a \"variant\"";
            return false;
        }
        if (!v.when.empty() && !flags.count(v.when)) {
            err = "variant '" + v.variant + "' of '" + v.layer + "' waits for unknown flag '" + v.when + "'";
            return false;
        }
    }
    for (const ObjectiveDef& o : d.objectives) {
        const std::string& f = flags.count(o.until) ? o.orElse : o.until;
        if (!flags.count(f) && !(f.empty() && flags.count(o.until))) {
            err = "objective '" + o.text + "' waits for unknown flag '" + f + "'";
            return false;
        }
    }
    return checkAudio(d, flags, err);
}

} // namespace

const ItemDef* GameData::item(const std::string& id) const { return findById(items, id); }
const PropDef* GameData::prop(const std::string& id) const { return findById(props, id); }
int GameData::ingredientNeed(const std::string& kind) const
{
    int least = 0;
    for (const RecipeDef& r : recipes)
        if (const auto n = r.needs.find(kind); n != r.needs.end() && (least == 0 || n->second < least))
            least = n->second;
    return std::max(least, 1);
}
const InteractDef* GameData::interactable(const std::string& id) const
{
    return findById(interactables, id);
}
const DoorLockDef* GameData::doorLock(const std::string& group) const
{
    for (const DoorLockDef& l : doorLocks)
        if (l.group == group)
            return &l;
    return nullptr;
}
const RegionDef* GameData::region(const std::string& id) const
{
    return findById(regions, id);
}

const ItemDef* GameData::itemForProp(const std::string& propId) const
{
    for (const ItemDef& i : items)
        if (i.prop == propId)
            return &i;
    return nullptr;
}

bool GameData::sophiaSpeaks(const std::string& voiceId) const
{
    return voiceId.starts_with("sophia") ||
           std::any_of(sophiaReactions.begin(), sophiaReactions.end(), [&](const SophReactionDef& r) {
               return std::find(r.lines.begin(), r.lines.end(), voiceId) != r.lines.end();
           });
}

std::string GameData::callWords(const std::string& name, unsigned pick, bool need) const
{
    need = need && !sophiaCall.needsUnnamed.empty();
    const std::vector<std::string>& named = need ? sophiaCall.needs : sophiaCall.lines;
    const std::vector<std::string>& from = name.empty() || named.empty()
                                               ? (need ? sophiaCall.needsUnnamed : sophiaCall.unnamed)
                                               : named;
    if (from.empty())
        return {};
    std::string s = from[pick % from.size()];
    for (size_t at = s.find("{name}"); at != std::string::npos; at = s.find("{name}", at + name.size()))
        s.replace(at, 6, name);
    return s;
}

std::string GameData::lineOf(const std::string& message) const
{
    if (message.size() > 1 && message[0] == '@')
        return message.substr(1);
    const auto it = audio.spoken.find(message);
    return it == audio.spoken.end() ? std::string() : it->second;
}

std::string GameData::words(const std::string& message) const
{
    if (message.size() < 2 || message[0] != '@')
        return message;
    const auto it = audio.lines.find(message.substr(1));
    return it == audio.lines.end() ? std::string() : it->second.words;
}

const MissionDef* GameData::mission(const std::string& id) const
{
    for (const MissionDef& m : missions)
        if (m.id == id)
            return &m;
    return nullptr;
}

const SurfaceDef* GameData::surface(int mat) const
{
    for (const SurfaceDef& s : surfaces)
        if (s.mat == mat)
            return &s;
    return nullptr;
}

namespace {
// The first "@id" in the data that names no voice line ("" = all are known).
std::string unknownLine(const Json& j, const std::map<std::string, std::string>& voices)
{
    if (j.type == Json::Type::String)
        return j.s.size() > 1 && j.s[0] == '@' && !voices.count(j.s.substr(1)) ? j.s : std::string();
    for (const Json& child : j.arr)
        if (std::string bad = unknownLine(child, voices); !bad.empty())
            return bad;
    return {};
}
} // namespace

bool parseGameData(const std::string& src, GameData& out, std::string& err)
{
    Json root;
    if (!Json::parse(src, root, err))
        return false;
    if (root.type != Json::Type::Object) {
        err = "game data must be a JSON object";
        return false;
    }
    GameData d;
    d.title = text(root, "title", d.title);
    d.intro = text(root, "intro");
    const Json* spawn = root.find("spawn");
    if (!spawn || !vec3Of(*spawn, "pos", d.spawn)) {
        err = "missing \"spawn\": { \"pos\": [x, y, z] }";
        return false;
    }
    d.spawnYawDeg = number(*spawn, "yaw", 0.f);
    if (const Json* c = root.find("chopping")) {
        d.chopping.blockTop = number(*c, "blockTop", 0.f);
        d.chopping.round = text(*c, "round");
        d.chopping.roundHalf = text(*c, "roundHalf");
        d.chopping.coconut = text(*c, "coconut");
        d.chopping.coconutHalf = text(*c, "coconutHalf");
    }
    if (const Json* f = root.find("film")) {
        d.film.pictures = text(*f, "pictures");
        d.film.sound = text(*f, "sound");
        d.film.rate = number(*f, "rate", d.film.rate);
        if (d.film.pictures.empty() || d.film.rate <= 0.f) {
            err = "film: needs \"pictures\" and a \"rate\" above 0";
            return false;
        }
    }
    if (const Json* open = root.find("opening")) {
        const auto& seat = list(*open, "seat");
        if (seat.size() == 2) {
            d.openingSits = true;
            d.openingSeat = { float(seat[0].n), float(seat[1].n) };
        }
        d.openingYawDeg = number(*open, "yaw", d.spawnYawDeg);
        d.openingTalkAfter = number(*open, "talkAfter", d.openingTalkAfter);
    }
    if (const Json* p = root.find("player")) {
        PlayerParams& q = d.player;
        q.height = number(*p, "height", q.height);
        q.radius = number(*p, "radius", q.radius);
        q.eye = number(*p, "eye", q.eye);
        q.walkSpeed = number(*p, "walkSpeed", q.walkSpeed);
        q.runSpeed = number(*p, "runSpeed", q.runSpeed);
        q.jumpSpeed = number(*p, "jumpSpeed", q.jumpSpeed);
        q.gravity = number(*p, "gravity", q.gravity);
        q.stepHeight = number(*p, "stepHeight", q.stepHeight);
        q.waterLevel = number(*p, "waterLevel", q.waterLevel);
        q.maxDive = number(*p, "maxDive", q.maxDive);
        q.swimLimit = number(*p, "swimLimit", q.swimLimit);
        if (!(q.height > 0.2f && q.radius > 0.05f && q.radius < 1.f && q.eye > 0.f &&
              q.eye <= q.height && q.gravity > 0.f && q.stepHeight >= 0.f)) {
            err = "\"player\": values out of range";
            return false;
        }
    }
    d.reach = number(root, "reach", d.reach);
    if (const Json* dig = root.find("dig")) {
        d.digDiameter = number(*dig, "diameter", d.digDiameter);
        d.pickDiameter = number(*dig, "pickDiameter", d.pickDiameter);
        d.digRough = std::clamp(number(*dig, "rough", d.digRough), 0.f, 0.5f);
        d.animalRefusal = text(*dig, "animalRefusal", d.animalRefusal);
    }

    if (const Json* c = root.find("clock"); c && c->type == Json::Type::Object) {
        d.clock.enabled = true;
        d.clock.start = timeOfDay(text(*c, "start"));
        d.clock.stop = timeOfDay(text(*c, "stop"));
        d.clock.secondsPerMinute = number(*c, "secondsPerMinute", 3.f);
        d.clock.morning = c->find("morning") ? timeOfDay(text(*c, "morning")) : -1.f;
        const std::string night = text(*c, "night");
        d.clock.nightAt = night.empty() ? d.clock.stop : timeOfDay(night);
        d.clock.nightFalls = flagOf(*c, "nightFalls", false);
    }
    if (const Json* s = root.find("storm"); s && s->type == Json::Type::Object) {
        d.storm.enabled = true;
        d.storm.until = timeOfDay(text(*s, "until"));
        d.storm.clear = timeOfDay(text(*s, "clear"));
        if (!d.clock.enabled || d.storm.until < 0.f || !(d.storm.clear > d.storm.until)) {
            err = "\"storm\" needs a \"clock\", and \"until\" before \"clear\" (\"HH:MM\")";
            return false;
        }
    }
    if (const Json* p = root.find("power"); p && p->type == Json::Type::Object) {
        d.power.when = text(*p, "when");
        d.power.lamps = strings(*p, "lamps");
        if (d.power.when.empty() || d.power.lamps.empty()) {
            err = "\"power\" needs \"when\" (a flag) and \"lamps\" (files of micro objects)";
            return false;
        }
    }
    if (const Json* n = root.find("needs"); n && n->type == Json::Type::Object) {
        d.needs.enabled = true;
        d.needs.thirstMinutes = number(*n, "thirstMinutes", d.needs.thirstMinutes);
        d.needs.hungerMinutes = number(*n, "hungerMinutes", d.needs.hungerMinutes);
        d.needs.refillMinutes = number(*n, "refillMinutes", d.needs.refillMinutes);
        d.needs.drinksPerDay = number(*n, "drinksPerDay", 0.f);
        d.needs.mealsPerDay = number(*n, "mealsPerDay", 0.f);
        d.needs.tireMinutes = number(*n, "tireMinutes", d.needs.tireMinutes);
        d.needs.sitMinutes = number(*n, "sitMinutes", d.needs.sitMinutes);
        d.needs.tireStroke = number(*n, "tireStroke", d.needs.tireStroke);
        d.needs.tireWell = number(*n, "tireWell", d.needs.tireWell);
        d.needs.thirstVoice = text(*n, "thirstVoice");
        d.needs.hungerVoice = text(*n, "hungerVoice");
        if (!(d.needs.thirstMinutes > 0.f && d.needs.hungerMinutes > 0.f &&
              d.needs.refillMinutes > 0.f && d.needs.tireMinutes > 0.f &&
              d.needs.sitMinutes > 0.f && d.needs.drinksPerDay >= 0.f && d.needs.mealsPerDay >= 0.f)) {
            err = "\"needs\": the minutes must be more than zero";
            return false;
        }
        if (d.clock.enabled) {
            const float from = d.clock.morning >= 0.f ? d.clock.morning : d.clock.start;
            const float day = std::max(d.clock.nightAt, d.clock.stop) - from; // hours = minutes at 1 s a minute
            const auto often = [&](float times, float& first) {
                if (times > 0.f && day > 0.f) // (he is told at a third of the meter)
                    first = 1.5f * day * d.clock.secondsPerMinute / times;
                return times > 0.f && day > 0.f;
            };
            if (often(d.needs.drinksPerDay, d.needs.thirstMinutes))
                d.needs.drinkLasts = d.needs.thirstMinutes;
            if (often(d.needs.mealsPerDay, d.needs.hungerMinutes))
                d.needs.mealLasts = d.needs.hungerMinutes;
        }
    }
    if (const Json* v = root.find("dive"); v && v->type == Json::Type::Object) {
        d.dive.enabled = true;
        d.dive.airSeconds = number(*v, "airSeconds", d.dive.airSeconds);
        d.dive.recoverSeconds = number(*v, "recoverSeconds", d.dive.recoverSeconds);
        if (!(d.dive.airSeconds > 1.f && d.dive.recoverSeconds > 0.f)) {
            err = "\"dive\": airSeconds must be more than one and recoverSeconds more than zero";
            return false;
        }
    }
    if (const Json* v = root.find("guidance"); v && v->type == Json::Type::Object) {
        d.guide.stuckSeconds = number(*v, "stuckSeconds", d.guide.stuckSeconds);
        d.guide.glint = number(*v, "glint", d.guide.glint);
        d.guide.glintLess = number(*v, "glintLess", d.guide.glintLess);
        if (!(d.guide.stuckSeconds >= 0.f && d.guide.glint >= 0.f && d.guide.glintLess >= 0.f)) {
            err = "\"guidance\": stuckSeconds, glint and glintLess must not be negative";
            return false;
        }
    }
    if (const Json* q = root.find("quarry"); q && q->type == Json::Type::Object) {
        for (const Json& m : list(*q, "mats"))
            d.quarry.mats.push_back(int(m.num(-1)));
        d.quarry.strikes = int(number(*q, "strikes", float(d.quarry.strikes)));
        d.quarry.need = int(number(*q, "need", float(d.quarry.need)));
        if (d.quarry.mats.empty() || d.quarry.strikes < 1 || d.quarry.need < 1) {
            err = "\"quarry\": needs \"mats\", and strikes and need of at least 1";
            return false;
        }
    }
    if (const Json* w = root.find("well"); w && w->type == Json::Type::Object) {
        d.well.enabled = true;
        d.well.voice = text(*w, "voice");
        const auto mats = [&](const char* key, std::vector<int>& into) {
            if (w->find(key)) {
                into.clear();
                for (const Json& m : list(*w, key))
                    into.push_back(int(m.num(-1)));
            }
        };
        mats("ground", d.well.ground);
        mats("sand", d.well.sand);
        d.well.radius = number(*w, "radius", d.well.radius);
        d.well.stone = int(number(*w, "stone", float(d.well.stone)));
        d.well.waterLevel = number(*w, "waterLevel", d.well.waterLevel);
        d.well.rings = int(number(*w, "rings", float(d.well.rings)));
        d.well.needs = strings(*w, "needs");
        d.well.missing = text(*w, "missing", "Something is missing.");
        d.well.missingVoice = text(*w, "missingVoice");
        if (!(d.well.radius > 0.1f && d.well.radius < 0.5f) || d.well.rings < 1) {
            err = "\"well\": radius 0.1 to 0.5 and at least one ring";
            return false;
        }
    }
    for (const auto& [key, spot] :
         { std::pair<const char*, SpotDef*> { "table", &d.table }, { "barrel", &d.barrel } }) {
        const Json* o = root.find(key);
        if (!o || o->type != Json::Type::Object)
            continue;
        if (!vec3Of(*o, "pos", spot->pos)) {
            err = std::string("\"") + key + "\": missing pos";
            return false;
        }
        spot->radius = number(*o, "radius", spot->radius);
        spot->enabled = true;
    }
    if (const Json* r = root.find("rainBarrel"); r && r->type == Json::Type::Object) {
        RainDef& rain = d.rain;
        rain.radius = number(*r, "radius", rain.radius);
        rain.bottles = int(number(*r, "bottles", float(rain.bottles)));
        rain.mission = text(*r, "mission");
        rain.last = text(*r, "last");
        rain.low = text(*r, "low");
        rain.empty = text(*r, "empty");
        rain.holds = text(*r, "holds");
        rain.dry = text(*r, "dry");
        rain.well = text(*r, "well");
        if (!vec3Of(*r, "pos", rain.pos) || rain.bottles < 1) {
            err = "\"rainBarrel\": needs a pos and at least one bottle of water";
            return false;
        }
        rain.enabled = true;
    }
    if (const Json* c = root.find("chop"); c && c->type == Json::Type::Object) {
        d.chop.enabled = true;
        d.chop.ability = text(*c, "ability", d.chop.ability);
        d.chop.strikes = int(number(*c, "strikes", float(d.chop.strikes)));
        d.chop.need = int(number(*c, "need", float(d.chop.need)));
        if (const Json* r = c->find("logs"); r && r->type == Json::Type::Object) {
            d.chop.rounds = true;
            d.chop.perRound = std::max(1, int(number(*r, "perLog", float(d.chop.perRound))));
            d.chop.carry = std::max(1, int(number(*r, "carry", float(d.chop.carry))));
            d.chop.pileNeeds = strings(*r, "needs");
            d.chop.pilePrompt = text(*r, "prompt", d.chop.pilePrompt);
            d.chop.pileMissing = text(*r, "missing", "You have nothing to carry them in.");
            d.chop.pileFull = text(*r, "full", "You carry all the logs you can.");
            d.chop.noRound = text(*r, "none", "There is no log to split.");
            d.chop.putPrompt = text(*r, "put", d.chop.putPrompt);
            d.chop.bare = text(*r, "bare", d.chop.bare);
            d.chop.leavePrompt = text(*r, "leave", d.chop.leavePrompt);
            for (const Json& b : list(*r, "piles")) {
                SpotDef spot;
                vec3Of(b, "pos", spot.pos);
                spot.radius = float(number(b, "radius", 0.8f));
                d.chop.piles.push_back(spot);
            }
        }
        for (const Json& b : list(*c, "blocks")) {
            SpotDef spot;
            if (!vec3Of(b, "pos", spot.pos)) {
                err = "\"chop\": each block needs a pos";
                return false;
            }
            spot.radius = number(b, "radius", spot.radius);
            spot.enabled = true;
            d.chop.blocks.push_back(spot);
        }
        if (d.chop.blocks.empty() || d.chop.strikes < 1 || d.chop.need < 1) {
            err = "\"chop\": needs \"blocks\", and strikes and need of at least 1";
            return false;
        }
    }
    if (const Json* f = root.find("felling"); f && f->type == Json::Type::Object) {
        FellingDef& w = d.felling;
        w.enabled = true;
        w.trees = text(*f, "trees", w.trees);
        w.ability = text(*f, "ability", w.ability);
        w.saw = text(*f, "saw", "");
        w.sawMissing = text(*f, "sawMissing", "");
        w.blows = int(number(*f, "blows", float(w.blows)));
        w.limbing = int(number(*f, "limbing", float(w.limbing)));
        w.logs = int(number(*f, "logs", float(w.logs)));
        w.cut = int(number(*f, "cut", float(w.cut)));
        w.height = number(*f, "height", w.height);
        w.fallSeconds = number(*f, "fallSeconds", w.fallSeconds);
        w.sproutHours = number(*f, "sproutHours", w.sproutHours);
        w.prompt = text(*f, "prompt", w.prompt);
        w.her = text(*f, "her", "");
        w.animal = text(*f, "animal", "");
        if (w.trees.empty() || w.blows < 1 || w.limbing < 1 || w.logs < 1 || w.logs > 16 || w.cut < 1 ||
            !(w.height >= 0.2f && w.fallSeconds > 0.f && w.sproutHours > 0.f)) {
            err = "\"felling\": needs \"trees\", counts of at least 1, height, fallSeconds and sproutHours";
            return false;
        }
    }
    if (const Json* o = root.find("outhouse"); o && o->type == Json::Type::Object)
        if (!parseOuthouse(*o, d.outhouse, err))
            return false;
    if (const Json* o = root.find("animals"); o && o->type == Json::Type::Object)
        if (!parseAnimals(*o, d.animals, err))
            return false;
    if (const Json* f = root.find("fire"); f && f->type == Json::Type::Object)
        if (!parseFire(*f, "fire", d.fire, err))
            return false;
    if (const Json* f = root.find("stove"); f && f->type == Json::Type::Object) {
        d.stove.flag = "stove";
        if (!parseFire(*f, "stove", d.stove, err))
            return false;
    }
    for (const Json& o : list(root, "climbables")) {
        Climbable c;
        if (!vec3Of(o, "base", c.base)) {
            err = "\"climbables\": each needs a base";
            return false;
        }
        c.height = number(o, "height", c.height);
        c.radius = number(o, "radius", c.radius);
        if (!(c.height > 1.5f && c.radius > 0.f)) {
            err = "\"climbables\": height over 1.5 and a radius";
            return false;
        }
        d.climbables.push_back(c);
    }
    for (const Json& o : list(root, "surfaces")) {
        SurfaceDef s;
        s.mat = material(o, "mat");
        s.name = text(o, "name");
        s.sound = text(o, "sound", "stone");
        s.diggable = flagOf(o, "diggable", false);
        s.hard = flagOf(o, "hard", false);
        d.surfaces.push_back(std::move(s));
    }
    if (const Json* c = root.find("carry"); c && c->type == Json::Type::Object) {
        d.carryNeeds = text(*c, "needs");
        d.carryMissing = text(*c, "missing", "You have nothing to carry it in.");
    }
    for (const Json& o : list(root, "props")) {
        PropDef p;
        p.id = text(o, "id");
        p.file = text(o, "file");
        vec3Of(o, "pos", p.pos);
        p.yawDeg = number(o, "yaw", 0.f);
        p.tiltDeg = number(o, "tilt", 0.f);
        p.scale = number(o, "scale", 1.f);
        vec3Of(o, "slide", p.slide);
        p.slideWhen = text(o, "slideWhen");
        p.swing = float(number(o, "swing", 0.f));
        vec3Of(o, "hinge", p.hinge);
        vec3Of(o, "swingAxis", p.swingAxis);
        if (!(glm::length(p.swingAxis) > 1e-3f)) {
            err = "prop '" + p.id + "': \"swingAxis\" needs a direction";
            return false;
        }
        p.showWhen = text(o, "showWhen");
        p.hideWhen = text(o, "hideWhen");
        p.held = flagOf(o, "held", false);
        p.decor = flagOf(o, "decor", false);
        d.props.push_back(std::move(p));
    }
    for (const Json& o : list(root, "doorLocks")) {
        DoorLockDef l;
        l.group = text(o, "group");
        l.needs = strings(o, "needs");
        l.missing = text(o, "missing", "Locked.");
        l.missingVoice = text(o, "missingVoice");
        l.unlock = text(o, "unlock");
        l.flag = text(o, "flag");
        if (l.group.empty()) {
            err = "\"doorLocks\": each needs a group";
            return false;
        }
        if (l.needs.empty()) {
            err = "\"doorLocks\": group '" + l.group + "' needs at least one flag";
            return false;
        }
        d.doorLocks.push_back(std::move(l));
    }
    for (const Json& o : list(root, "machines")) {
        MachineDef m;
        m.layer = text(o, "layer");
        m.runsWhen = text(o, "runsWhen");
        m.brokenFile = text(o, "brokenFile");
        d.machines.push_back(std::move(m));
    }
    for (const Json& o : list(root, "variants")) {
        VariantDef v;
        v.layer = text(o, "layer");
        v.variant = text(o, "variant");
        v.when = text(o, "when");
        d.variants.push_back(std::move(v));
    }
    for (const Json& o : list(root, "items")) {
        ItemDef i;
        i.id = text(o, "id");
        i.name = text(o, "name", i.id);
        i.prop = text(o, "prop");
        i.prompt = text(o, "prompt", "Pick up " + i.name);
        i.message = text(o, "message");
        i.grants = strings(o, "grants");
        i.buried = flagOf(o, "buried", false);
        i.until = text(o, "until");
        i.lightNeeds = strings(o, "lightNeeds");
        i.lightMissing = text(o, "lightMissing", "You have nothing to light it with.");
        i.note = text(o, "note");
        i.meal = flagOf(o, "meal", false);
        i.cook = flagOf(o, "cook", false);
        i.icon = text(o, "icon");
        i.ingredient = text(o, "ingredient");
        i.growMinutes = number(o, "growMinutes", 0.f);
        i.tool = text(o, "tool");
        i.toolName = text(o, "toolName", i.name);
        i.held = text(o, "held");
        i.eatMessage = text(o, "eat");
        i.bite = number(o, "bite", 0.f);
        if (!parseEffects(o, i.id, i.effects, err))
            return false;
        if (const std::string voice = text(o, "voice"); !voice.empty())
            i.effects.insert(i.effects.begin(), { Effect::Kind::Voice, voice });
        d.items.push_back(std::move(i));
    }
    for (const Json& o : list(root, "interactables")) {
        InteractDef i;
        i.id = text(o, "id");
        i.prompt = text(o, "prompt", "Use");
        i.missing = text(o, "missing", "Something is missing.");
        i.layer = text(o, "layer");
        if (i.layer.empty() && !vec3Of(o, "pos", i.pos)) {
            err = "interactable '" + i.id + "': missing pos";
            return false;
        }
        if (!i.layer.empty() && !vec3Of(o, "pos", i.pos))
            i.pos = glm::vec3(0.f); // optional home; the layer is followed
        if (!vec3Of(o, "to", i.to))
            i.to = i.pos;
        i.radius = number(o, "radius", i.radius);
        i.needs = strings(o, "needs");
        i.missingVoice = text(o, "missingVoice");
        if (const Json* each = o.find("missingEach"); each && each->type == Json::Type::Object)
            for (size_t k = 0; k < each->keys.size(); ++k)
                i.missingEach[each->keys[k]] = each->arr[k].str();
        i.dusk = flagOf(o, "dusk", false);
        i.restText = text(o, "restText");
        i.restNight = text(o, "restNight");
        i.enabled = flagOf(o, "enabled", true);
        i.repeat = flagOf(o, "repeat", false);
        i.overChat = flagOf(o, "overChat", false);
        i.withChat = flagOf(o, "withChat", false);
        i.offer = strings(o, "offer");
        i.unless = strings(o, "unless");
        if (!parseEffects(o, i.id, i.effects, err))
            return false;
        if (const Json* t = o.find("tells")) {
            i.tells = { text(*t, "he"), text(*t, "facts"), strings(*t, "voice"), text(*t, "message") };
            if (i.tells.facts.empty() || i.tells.message.empty()) {
                err = "interactable '" + i.id + "': 'tells' needs both 'facts' and the 'message' for "
                      "a game without a model";
                return false;
            }
        }
        d.interactables.push_back(std::move(i));
    }
    if (const Json* soph = root.find("sophia")) {
        for (const Json& o : list(*soph, "work")) {
            SophWorkDef w;
            w.id = text(o, "id");
            w.everyLo = float(number(o, "everyLo", 0.1));
            w.everyHi = float(number(o, "everyHi", w.everyLo));
            w.needs = strings(o, "needs");
            w.uses = text(o, "uses");
            w.wood = int(number(o, "wood", 0.f));
            w.item = text(o, "item");
            w.water = flagOf(o, "water", false);
            w.fuel = float(number(o, "fuel", 0.f));
            w.line = text(o, "line");
            w.message = text(o, "message");
            d.sophiaWork.push_back(std::move(w));
        }
        if (const Json* aff = soph->find("affinity")) {
            d.sophiaWarmAt = int(number(*aff, "warm", d.sophiaWarmAt));
            d.sophiaCloseAt = int(number(*aff, "close", d.sophiaCloseAt));
            d.sophiaLoveAt = int(number(*aff, "inlove", d.sophiaLoveAt));
            d.sophiaWarmMessage = text(*aff, "warmMessage", d.sophiaWarmMessage);
            d.sophiaCloseMessage = text(*aff, "closeMessage", d.sophiaCloseMessage);
            d.sophiaLoveMessage = text(*aff, "inloveMessage", d.sophiaLoveMessage);
            d.sophiaCoolMessage = text(*aff, "coolMessage");
            for (const Json& o : list(*aff, "points")) {
                SophAffinityDef a;
                a.flag = text(o, "flag");
                a.points = int(number(o, "points", 0.f));
                d.sophiaAffinity.push_back(std::move(a));
            }
        }
        for (const Json& o : list(*soph, "reactions")) {
            SophReactionDef r;
            r.id = text(o, "id");
            r.hint = text(o, "hint");
            r.needs = strings(o, "needs");
            r.fallback = text(o, "fallback");
            r.lines = strings(o, "lines");
            r.cooldown = float(number(o, "cooldown", r.cooldown));
            r.leans = flagOf(o, "leans", false);
            r.gesture = text(o, "gesture");
            r.feel = text(o, "feel");
            r.he = text(o, "he");
            r.breaks = text(o, "breaks");
            d.sophiaReactions.push_back(std::move(r));
        }
        if (const Json* feelings = soph->find("feelings"); feelings && feelings->type == Json::Type::Object)
            for (size_t k = 0; k < feelings->keys.size(); ++k) {
                const Json& o = feelings->arr[k];
                SophFeelDef f;
                f.hint = text(o, "hint");
                f.sound = text(o, "sound");
                f.voice = float(number(o, "voice", f.voice));
                f.pace = float(number(o, "pace", f.pace));
                f.smile = float(number(o, "smile", f.smile));
                f.lids = float(number(o, "lids", f.lids));
                f.headDown = float(number(o, "headDown", f.headDown));
                f.sorrow = std::clamp(float(number(o, "sorrow", f.sorrow)), 0.f, 1.f);
                f.tilt = float(number(o, "tilt", f.tilt));
                f.flirts = flagOf(o, "flirts", false);
                if (o.find("eyes"))
                    f.eyes = text(o, "eyes");
                if ((f.eyes != "him" && f.eyes != "hold" && f.eyes != "down" && f.eyes != "away") ||
                    std::min({ f.voice, f.pace, f.smile, f.lids }) < 0.f ||
                    std::max({ f.pace, f.smile, f.lids }) > 1.f || f.voice > 2.f) {
                    err = "sophia feeling '" + feelings->keys[k] +
                          "': eyes are him, hold, down or away; pace, smile and lids go from 0 to 1, voice to 2";
                    return false;
                }
                d.sophiaFeelings[feelings->keys[k]] = std::move(f);
            }
        for (const SophReactionDef& r : d.sophiaReactions)
            if (!r.feel.empty() && !d.sophiaFeelings.count(r.feel)) {
                err = "sophia reaction '" + r.id + "': no such feeling '" + r.feel + "'";
                return false;
            }
        for (const Json& o : list(*soph, "gaze")) {
            SophGazeDef g;
            g.flag = text(o, "flag");
            g.listen = float(number(o, "listen", g.listen));
            g.speak = float(number(o, "speak", g.speak));
            g.aside = float(number(o, "aside", g.aside));
            g.smile = float(number(o, "smile", g.smile));
            g.lids = float(number(o, "lids", g.lids));
            g.tilt = float(number(o, "tilt", g.tilt));
            g.dip = float(number(o, "dip", g.dip));
            g.soft = float(number(o, "soft", g.soft));
            g.nearTo = float(number(o, "near", g.nearTo));
            g.flirtHand = flagOf(o, "flirtHand", false);
            const std::vector<Json>& every = list(o, "flirtEvery");
            if (every.size() == 2)
                g.flirtEvery = { float(every[0].num(0)), float(every[1].num(0)) };
            if (std::min({ g.listen, g.speak, g.aside, g.smile, g.lids, g.dip, g.flirtEvery.x }) < 0.f ||
                !(g.soft > 0.f && g.soft <= 2.f) || g.nearTo < 0.5f ||
                std::max({ g.listen, g.speak, g.aside, g.smile, g.lids }) > 1.f ||
                g.flirtEvery.x > g.flirtEvery.y || every.size() == 1 || every.size() > 2 ||
                g.flag.empty() != d.sophiaGaze.empty()) {
                err = "sophia gaze '" + g.flag + "': listen, speak, aside, smile and lids go from 0 to 1, soft to 2, near from 0.5 on, "
                      "flirtEvery is [least, most] seconds, and only the first entry has no flag";
                return false;
            }
            d.sophiaGaze.push_back(std::move(g));
        }
        for (const Json& o : list(*soph, "gestures")) {
            SophGestureDef g;
            g.id = text(o, "id");
            g.clip = text(o, "clip");
            g.when = text(o, "when");
            g.from = text(o, "from");
            g.seconds = float(number(o, "seconds", g.seconds));
            g.again = float(number(o, "again", g.again));
            g.within = float(number(o, "within", g.within));
            g.self = flagOf(o, "self", false);
            g.quick = flagOf(o, "quick", false);
            g.notOver = strings(o, "notOver");
            const bool twice = std::any_of(d.sophiaGestures.begin(), d.sophiaGestures.end(),
                                           [&](const SophGestureDef& q) { return q.id == g.id; });
            if (g.id.empty() || twice || !sophiaGestureKnown(g.when) || !(g.seconds > 0.f) || g.again < 0.f ||
                g.within < 0.f) {
                err = "sophia gesture '" + g.id + "': an id of its own, a known occasion (not '" + g.when +
                      "') and more than 0 seconds";
                return false;
            }
            d.sophiaGestures.push_back(std::move(g));
        }
        for (const Json& o : list(*soph, "story"))
            d.sophiaStory.push_back({ text(o, "flag"), text(o, "text"), text(o, "unseen"), strings(o, "about"), strings(o, "unless") });
        if (const Json* will = soph->find("will"); will && !parseWill(*will, d.sophiaWill, err))
            return false;
        if (const Json* timing = soph->find("timing"); timing && !parseTiming(*timing, d.sophiaTiming, err))
            return false;
        for (const Json& o : list(*soph, "projects"))
            d.sophiaProjects.push_back({ text(o, "id"), text(o, "what"), text(o, "parts"), strings(o, "steps") });
        for (const Json& o : list(*soph, "moments"))
            d.sophiaMoments.push_back({ text(o, "flag"), text(o, "regard"), text(o, "text"), text(o, "feel") });
        for (const Json& o : list(*soph, "topics")) {
            SophTopicDef t;
            t.id = text(o, "id");
            t.when = text(o, "when");
            t.tell = text(o, "tell");
            t.about = strings(o, "about");
            t.his = strings(o, "his");
            d.sophiaTopics.push_back(std::move(t));
        }
        if (const Json* chat = soph->find("chat")) {
            d.sophiaChat.system = text(*chat, "system");
            d.sophiaChat.regard.her = strings(*chat, "her");
            d.sophiaChat.onlyTalk = strings(*chat, "onlyTalk");
            for (const Json& o : list(*chat, "regard")) {
                SophRegardKind k;
                k.id = text(o, "id");
                k.means = text(o, "means");
                k.noticed = text(o, "noticed");
                k.tired = text(o, "tired");
                k.words = strings(o, "words");
                k.ofHer = strings(o, "ofHer");
                k.asks = flagOf(o, "asks", false);
                k.sure = flagOf(o, "sure", false);
                k.toHer = flagOf(o, "toHer", false);
                k.once = flagOf(o, "once", false);
                k.until = text(o, "until");
                k.then = text(o, "then");
                for (const Json& p : list(o, "points"))
                    k.points.push_back(float(p.num(0)));
                if (const Json* m = o.find("moves"))
                    for (size_t i = 0; i < m->keys.size(); ++i)
                        k.moves[m->keys[i]] = float(m->arr[i].num(0));
                if (k.id.empty() || k.points.empty()) {
                    err = "sophia chat regard '" + k.id + "' needs an id and points";
                    return false;
                }
                d.sophiaChat.regard.kinds.push_back(std::move(k));
            }
        }
        if (const Json* chat = soph->find("chat"))
            for (const Json& o : list(*chat, "measures")) {
                SophMeasureDef m;
                m.id = text(o, "id");
                m.start = float(number(o, "start", 0.0));
                m.fadeMinutes = float(number(o, "fadeMinutes", 0.0));
                d.sophiaChat.regard.measures.push_back(std::move(m));
            }
        const auto measured = [&](const std::string& id) {
            const auto& all = d.sophiaChat.regard.measures;
            return std::any_of(all.begin(), all.end(), [&](const SophMeasureDef& m) { return m.id == id; });
        };
        if (const Json* chat = soph->find("chat"))
            if (const Json* o = chat->find("cool")) {
                SophRegardDef& r = d.sophiaChat.regard;
                r.coolMeasure = text(*o, "measure");
                r.coolAt = float(number(*o, "at", 0.f));
                r.coolYou = text(*o, "you");
                if (!measured(r.coolMeasure) || r.coolAt <= 0.f || r.coolAt > 100.f) {
                    err = "sophia chat cool: measure names one of the measures, at lies in 0..100 and is not 0";
                    return false;
                }
            }
        for (const SophRegardKind& k : d.sophiaChat.regard.kinds)
            for (const auto& [id, by] : k.moves)
                if (!measured(id)) {
                    err = "sophia chat regard '" + k.id + "' moves unknown measure '" + id + "'";
                    return false;
                }
        for (const SophReactionDef& r : d.sophiaReactions)
            if (!r.he.empty() && !d.sophiaChat.regard.kind(r.he)) {
                err = "sophia reaction '" + r.id + "': his words count as unknown '" + r.he + "'";
                return false;
            }
        for (const Json& o : list(*soph, "give")) {
            SophGiveDef v;
            v.item = text(o, "item");
            v.ingredient = text(o, "ingredient");
            v.meal = flagOf(o, "meal", false);
            v.eases = text(o, "eases");
            v.keep = flagOf(o, "keep", false);
            v.takes = flagOf(o, "takes", false);
            v.flag = text(o, "flag");
            v.action = text(o, "action");
            v.lines = strings(o, "lines");
            v.full = text(o, "full");
            v.unready = text(o, "unready");
            if (v.lines.empty() || (!v.eases.empty() && v.eases != "hungry" &&
                                    v.eases != "thirsty" && v.eases != "cold")) {
                err = "sophia give '" + v.item + v.ingredient +
                      "' needs lines, and eases one of hungry, thirsty, cold";
                return false;
            }
            d.sophiaGive.push_back(std::move(v));
        }
        if (const Json* o = soph->find("bottle")) {
            d.sophiaBottle.asks = strings(*o, "asks");
            d.sophiaBottle.gives = text(*o, "gives");
            d.sophiaBottle.filled = text(*o, "filled");
            if (d.sophiaBottle.asks.empty() || d.sophiaBottle.filled.empty()) {
                err = "sophia bottle: needs asks and filled";
                return false;
            }
        }
        if (const Json* talk = soph->find("talk")) {
            SophTalkDef& t = d.sophiaTalk;
            if (talk->find("follow")) {
                const auto& span = list(*talk, "follow");
                if (span.size() != 2 || span[0].n < 0.0 || span[0].n > span[1].n) {
                    err = "sophia talk: follow is [SECONDS, SECONDS], the smaller first";
                    return false;
                }
                t.followLo = float(span[0].n);
                t.followHi = float(span[1].n);
            }
            t.chanceAsked = float(number(*talk, "chanceAsked", t.chanceAsked));
            t.chanceElse = float(number(*talk, "chanceElse", t.chanceElse));
            t.textWait = float(number(*talk, "textWait", t.textWait));
            t.hears = float(number(*talk, "hears", t.hears));
            t.restSeconds = float(number(*talk, "restSeconds", t.restSeconds));
            t.himWords = strings(*talk, "himWords");
            t.feelSeconds = float(number(*talk, "feelSeconds", t.feelSeconds));
            t.chatty = text(*talk, "chatty");
            t.quiet = text(*talk, "quiet");
            if (std::min(t.chanceAsked, t.chanceElse) < 0.f || std::max(t.chanceAsked, t.chanceElse) > 1.f) {
                err = "sophia talk: a chance is from 0 to 1";
                return false;
            }
            if (t.feelSeconds <= 0.f) {
                err = "sophia talk: feelSeconds is above 0";
                return false;
            }
        }
        for (const Json& o : list(*soph, "actions")) {
            SophActionDef a;
            a.id = text(o, "id");
            a.hint = text(o, "hint");
            a.phrases = strings(o, "phrases");
            a.saidAs = strings(o, "saidAs");
            const auto pair = [&](const char* key, glm::vec2& out) {
                const auto& v = list(o, key);
                if (v.size() != 2)
                    return false;
                size_t k = 0;
                for (const Json& n : v)
                    out[int(k++)] = float(n.n);
                return true;
            };
            a.here = flagOf(o, "here", false);
            a.hasSpot = pair("spot", a.spot) || a.here;
            a.gotoSpot = flagOf(o, "goto", false);
            if (!pair("face", a.face))
                a.face = a.spot;
            a.seconds = float(number(o, "seconds", 6.0));
            a.holdSeconds = float(number(o, "holdSeconds", 0.0));
            a.clip = text(o, "clip");
            a.tool = text(o, "tool");
            a.carry = text(o, "carry");
            a.stands = strings(o, "stands");
            a.offers = text(o, "offers");
            a.toolThere = flagOf(o, "toolThere", false);
            a.uses = text(o, "uses");
            a.asks = text(o, "asks");
            a.without = text(o, "without");
            if (const Json* f = o.find("fetch")) {
                const auto at = [&](const char* key, glm::vec2& out) {
                    const auto& v = list(*f, key);
                    if (v.size() == 2)
                        out = { float(v[0].num(0)), float(v[1].num(0)) };
                    return v.size() == 2;
                };
                a.trips = int(number(*f, "trips", 0.f));
                a.logs = a.trips > 0 ? 0 : int(number(*f, "logs", 1.f));
                a.fetchSeconds = float(number(*f, "seconds", a.fetchSeconds));
                a.fetchClip = text(*f, "clip");
                a.load = text(*f, "load");
                a.builds = flagOf(*f, "wood", false); // (where, is settled as she goes)
                const bool where = at("spot", a.fetchSpot) && at("face", a.fetchFace);
                if (!(where || a.builds) || (a.logs < 1 && a.trips < 1) || !a.hasSpot ||
                    a.gotoSpot || a.here) {
                    err = "sophia action '" + a.id + "': fetch needs spot, face and logs (or trips, and \"sets\"), and the action a spot to work at";
                    return false;
                }
            }
            if (const Json* w = o.find("warn")) {
                a.warnNear = float(number(*w, "near", 2.f));
                a.warns = strings(*w, "says");
            }
            if (const Json* grip = o.find("grip")) {
                a.hasGrip = vec3Of(*grip, "at", a.gripAt) && vec3Of(*grip, "turn", a.gripTurn);
                if (!a.hasGrip && (grip->find("at") || grip->find("turn") || !grip->find("hand"))) {
                    err = "sophia action '" + a.id + "': grip needs at and turn, [x,y,z] each, or only the hand's clip";
                    return false;
                }
                a.gripHand = text(*grip, "hand");
                a.gripLeft = text(*grip, "left");
            }
            a.sets = text(o, "sets");
            if (a.trips > 0 && a.sets.empty()) {
                err = "sophia action '" + a.id + "': loads of stones (\"trips\") need \"sets\"";
                return false;
            }
            a.plan = text(o, "plan");
            a.withHim = flagOf(o, "withHim", false);
            a.then = text(o, "then");
            a.instead = text(o, "instead");
            a.againMinutes = float(number(o, "againMinutes", 0.f));
            a.tires = float(number(o, "tires", 0.f));
            a.needs = strings(o, "needs");
            a.unless = strings(o, "unless");
            a.condition = text(o, "condition");
            a.wood = int(number(o, "wood", 0.f));
            a.item = text(o, "item");
            a.water = flagOf(o, "water", false);
            a.stones = int(number(o, "stones", 0.f));
            a.fuel = float(number(o, "fuel", 0.f));
            a.line = text(o, "line");
            a.message = text(o, "message");
            a.label = text(o, "label");
            for (const Json& w : list(o, "hours")) {
                // an hours window is written as [lo,hi] directly
                if (w.type != Json::Type::Array || w.arr.size() != 2) {
                    err = "sophia action '" + a.id + "': each hours window is [lo,hi]";
                    return false;
                }
                a.hours.emplace_back(float(w.arr[0].n), float(w.arr[1].n));
            }
            a.why = strings(o, "why");
            a.arrived = text(o, "arrived");
            a.idleOk = flagOf(o, "idleOk", false);
            a.drive = float(number(o, "drive", a.drive));
            if (const Json* no = o.find("refuse"); no && no->type == Json::Type::Object)
                for (size_t k = 0; k < no->keys.size(); ++k)
                    a.refuse[no->keys[k]] = no->arr[k].str();
            a.accept = text(o, "accept");
            a.asked = text(o, "asked");
            a.mishaps = strings(o, "mishaps");
            for (const Json& p : list(o, "swim"))
                a.swim.emplace_back(p.arr.size() == 2 ? glm::vec2(p.arr[0].num(0), p.arr[1].num(0))
                                                      : glm::vec2(std::numeric_limits<float>::quiet_NaN()));
            a.dive = flagOf(o, "dive", false);
            a.dryMinutes = float(number(o, "dryMinutes", 0.f));
            a.dressItem = text(o, "dressItem");
            a.dressShow = text(o, "dressShow");
            a.dressAsk = text(o, "dressAsk");
            a.dressMissing = text(o, "dressMissing");
            a.dressFinds = text(o, "dressFinds");
            if (const Json* s = o.find("sun")) {
                a.sun.towel = text(*s, "towel");
                a.sun.hisTowel = text(*s, "hisTowel");
                a.sun.clothes = text(*s, "clothes");
                a.sun.minutes = float(number(*s, "minutes", a.sun.minutes));
                a.sun.lies = text(*s, "lies");
                a.sun.dry = text(*s, "dry");
                a.sun.away = text(*s, "away");
                if (const Json* near = s->find("beside")) {
                    a.sun.besideNeeds = strings(*near, "needs");
                    a.sun.beside = text(*near, "says");
                }
            }
            a.stage = text(o, "stage");
            a.quiet = flagOf(o, "quiet", false);
            for (const Json& v : list(o, "visit")) {
                SophStopDef stop;
                const auto &at = list(v, "spot"), &to = list(v, "face");
                bool good = at.size() == 3 && to.size() == 2 && whenOf(v, stop.when);
                if (good) {
                    stop.spot = { float(at[0].num(0)), float(at[1].num(0)), float(at[2].num(0)) };
                    stop.face = { float(to[0].num(0)), float(to[1].num(0)) };
                }
                stop.door = text(v, "door");
                stop.open = flagOf(v, "open", false);
                stop.seconds = float(number(v, "seconds", stop.seconds));
                for (const Json& q : list(v, "beats")) {
                    SophStopDef::Beat beat;
                    good = good && whenOf(q, beat.when);
                    beat.at = float(number(q, "at", 0.0));
                    beat.near = float(number(q, "near", 0.0));
                    beat.shake = float(number(q, "shake", 0.0));
                    beat.line = text(q, "says");
                    beat.clip = text(q, "clip");
                    beat.hand = text(q, "hand");
                    beat.left = text(q, "left");
                    beat.sound = text(q, "sound");
                    // one sound again and again: "times", s from the beat
                    const std::vector<Json>& times = list(q, "times");
                    for (const Json& t : times) {
                        SophStopDef::Beat hit;
                        hit.at = beat.at + float(t.num(0));
                        hit.sound = beat.sound;
                        hit.when = beat.when;
                        stop.beats.push_back(std::move(hit));
                    }
                    if (!times.empty())
                        beat.sound.clear();
                    stop.beats.push_back(std::move(beat));
                }
                std::stable_sort(stop.beats.begin(), stop.beats.end(),
                                 [](const SophStopDef::Beat& x, const SophStopDef::Beat& y) { return x.at < y.at; });
                if (!good || stop.beats.empty() || stop.door.empty()) {
                    err = "sophia action '" + a.id + "': a stop of its visit needs a door, spot [x,y,z], face [x,z] and beats";
                    return false;
                }
                a.visit.push_back(std::move(stop));
            }
            if (!a.visit.empty() && (!a.hasSpot || a.here || a.gotoSpot || a.sets.empty())) {
                err = "sophia action '" + a.id + "': a visit needs a spot and sets, and no goto or here";
                return false;
            }
            if (!a.stage.empty() && a.stage != "kiss" && a.stage != "hug" && a.stage != "arm" &&
                a.stage != "lean" && a.stage != "lap") {
                err = "sophia action '" + a.id + "': unknown stage '" + a.stage + "'";
                return false;
            }
            if (const Json* p = o.find("persuade")) {
                a.persuade = strings(*p, "from");
                a.persuadeNeeds = strings(*p, "needs");
                a.persuadeWords = strings(*p, "words");
                a.persuaded = text(*p, "says");
                for (const std::string& r : a.persuade)
                    if (!a.refuse.count(r) || a.persuaded.empty()) {
                        err = "sophia action '" + a.id + "': persuade needs reasons of refuse, and says";
                        return false;
                    }
            }
            if (a.dive && (!a.hasSpot || a.here || !a.swim.empty())) {
                err = "sophia action '" + a.id + "': a dive needs a spot, and is no swim";
                return false;
            }
            if (!a.swim.empty() &&
                (a.swim.size() < 3 || !a.hasSpot || a.here ||
                 std::any_of(a.swim.begin(), a.swim.end(), [](glm::vec2 p) { return p != p; }))) {
                err = "sophia action '" + a.id + "': a swim needs a spot and three or more [x,z] points";
                return false;
            }
            if (const Json* e = o.find("eases"))
                for (size_t k = 0; k < e->keys.size(); ++k)
                    a.eases[e->keys[k]] = e->arr[k].str();
            for (const auto& [reason, line] : a.refuse)
                if (line.empty() || (reason != "night" && reason != "cold" && reason != "tired" &&
                                     reason != "again" && reason != "mood" && reason != "hurt" && reason != "needs" &&
                                     !(a.dive && reason == "hungry") &&
                                     (a.condition.empty() || reason != a.condition) &&
                                     std::find(a.needs.begin(), a.needs.end(), reason) == a.needs.end() &&
                                     std::find(a.unless.begin(), a.unless.end(), reason) == a.unless.end())) {
                    err = "sophia action '" + a.id + "': refuse '" + reason +
                          "' (use night, cold, tired, again, mood, hurt, needs, its condition, or one of its needs or unless, each with a line)";
                    return false;
                }
            d.sophiaActions.push_back(std::move(a));
        }
        if (const Json* o = soph->find("body")) {
            SophBodyDef& body = d.sophiaBody;
            body.enabled = true;
            const auto minutes = [&](const char* key, float& to) {
                to = float(number(*o, key, to));
                return to > 0.f;
            };
            bool good = minutes("waterMinutes", body.waterMinutes) &&
                        minutes("foodMinutes", body.foodMinutes) &&
                        minutes("tireMinutes", body.tireMinutes) &&
                        minutes("sitMinutes", body.sitMinutes) &&
                        minutes("coolMinutes", body.coolMinutes) &&
                        minutes("cheerMinutes", body.cheerMinutes) &&
                        minutes("gloomMinutes", body.gloomMinutes) &&
                        minutes("sleepHours", body.sleepHours);
            body.lieIn = float(number(*o, "lieIn", body.lieIn));
            for (const Json& p : list(*o, "sleepy")) { // [hour, how much], the hours rising
                if (p.type != Json::Type::Array || p.arr.size() != 2 ||
                    (!body.sleepy.empty() && float(p.arr[0].n) <= body.sleepy.back().first)) {
                    err = "sophia body: sleepy is [hour, how much] each, the hours rising";
                    return false;
                }
                body.sleepy.emplace_back(float(p.arr[0].n), float(p.arr[1].n));
            }
            body.dayWarmth = float(number(*o, "dayWarmth", body.dayWarmth));
            body.nightWarmth = float(number(*o, "nightWarmth", body.nightWarmth));
            body.wetChill = float(number(*o, "wetChill", body.wetChill));
            for (const char* id : { "cold", "tired", "hungry", "thirsty", "desperate" })
                if (const Json* st = o->find(id)) {
                    SophStateDef& s = body.states[id];
                    s.below = float(number(*st, "below", s.below));
                    s.say = text(*st, "say");
                    s.without = text(*st, "without");
                    s.his = text(*st, "his");
                    s.clip = text(*st, "clip");
                    s.eyes = float(number(*st, "eyes", s.eyes));
                    s.she = text(*st, "she");
                    s.you = text(*st, "you");
                    s.inBed = text(*st, "inBed");
                    s.woken = text(*st, "woken");
                    s.wokenSay = text(*st, "wokenSay");
                    good = good && s.below > 0.f && s.below < 1.f && std::abs(s.eyes) <= 0.6f;
                }
            if (!good) {
                err = "sophia body: its minutes are over 0, a state's `below` lies between 0 and 1, its `eyes` between -0.6 and 0.6";
                return false;
            }
        }
        if (const Json* o = soph->find("stands")) {
            SophStandsDef& s = d.sophiaStands;
            const auto way = [](const Json& w) {
                return SophStandDef { text(w, "clip"), float(number(w, "spirit", 0.f)) };
            };
            bool good = true;
            for (const Json& w : list(*o, "ways")) {
                s.ways.push_back(way(w));
                good = good && !s.ways.back().clip.empty();
            }
            const std::vector<Json>& every = list(*o, "every");
            if (every.size() == 2)
                s.every = { float(every[0].num(0)), float(every[1].num(0)) };
            if (const Json* w = o->find("waiting"))
                s.waiting = way(*w);
            s.waitSeconds = float(number(*o, "waitSeconds", s.waitSeconds));
            s.hands = strings(*o, "hands");
            s.loose = float(number(*o, "loose", 0.f));
            if (!good || s.ways.empty() || every.size() == 1 || every.size() > 2 || !(s.every.x > 2.f) ||
                s.every.y < s.every.x || !(s.waitSeconds > 0.f) || !(s.loose >= 0.f && s.loose <= 1.f)) {
                err = "sophia stands: `ways` each name a clip, `every` is [least, most] seconds over 2, `waitSeconds` over 0, `loose` 0 to 1";
                return false;
            }
        }
        if (const Json* o = soph->find("heart")) {
            SophHeartDef& heart = d.sophiaHeart;
            heart.first = float(number(*o, "first", heart.first));
            heart.pause = float(number(*o, "pause", heart.pause));
            for (const Json& q : list(*o, "stages")) {
                SophHeartDef::Stage stage;
                stage.you = text(q, "you");
                if (!whenOf(q, stage.when) || stage.you.empty()) {
                    err = "sophia heart: a stage needs you, nights are [from, to]";
                    return false;
                }
                heart.stages.push_back(std::move(stage));
            }
            for (const Json& q : list(*o, "moments")) {
                SophHeartDef::Moment m;
                m.id = text(q, "id");
                m.says = strings(q, "says");
                m.near = float(number(q, "near", m.near));
                m.alone = float(number(q, "alone", 0.0));
                m.does = text(q, "does");
                m.clip = text(q, "clip");
                m.seconds = float(number(q, "seconds", 0.0));
                if (const auto& f = list(q, "face"); f.size() == 2) {
                    m.hasFace = true;
                    m.face = { float(f[0].num(0)), float(f[1].num(0)) };
                }
                if (!whenOf(q, m.when) || m.id.empty() || m.says.empty() || (!m.clip.empty() && m.seconds <= 0.f)) {
                    err = "sophia heart moment '" + m.id + "': needs an id, says, and seconds with a clip";
                    return false;
                }
                heart.moments.push_back(std::move(m));
            }
            if (const Json* q = o->find("grudge")) {
                heart.grudge = text(*q, "flag");
                heart.grudgeLevel = float(number(*q, "level", 0.0));
                heart.excuseKind = text(*q, "excuse");
                heart.amendKind = text(*q, "kind");
                heart.amends = strings(*q, "amends");
                heart.refuse = text(*q, "refuse");
                heart.forgiven = text(*q, "forgiven");
                const auto kind = [&](const std::string& id) { return id.empty() || d.sophiaChat.regard.kind(id); };
                if (heart.grudge.empty() || heart.grudgeLevel < d.sophiaChat.regard.coolAt ||
                    heart.grudgeLevel > 100.f || !kind(heart.excuseKind) || !kind(heart.amendKind) ||
                    std::none_of(heart.moments.begin(), heart.moments.end(),
                                 [&](const SophHeartDef::Moment& m) { return m.id == heart.forgiven; })) {
                    err = "sophia heart grudge: needs a flag, a level from chat.cool up, kinds of chat.regard, "
                          "and forgiven, one of the moments";
                    return false;
                }
            }
        }
        if (const Json* o = soph->find("bag")) {
            SophBagDef& bag = d.sophiaBag;
            bag.enabled = true;
            bag.model = text(*o, "model");
            bag.track = text(*o, "track");
            bag.flag = text(*o, "flag");
            bag.action = text(*o, "action");
            bag.clip = text(*o, "clip");
            bag.seen = text(*o, "seen");
            bag.missed = text(*o, "missed");
            bag.missedFlag = text(*o, "missedFlag");
            bag.none = text(*o, "none");
            bag.found = text(*o, "found");
            bag.without = text(*o, "without");
            bag.with = text(*o, "with");
            bag.grab = float(number(*o, "grab", 0.0));
            bag.wear = float(number(*o, "wear", 0.0));
            bag.yawDeg = float(number(*o, "yaw", 0.0));
            const auto pairs = [&](const Json& from, const char* key, auto take) {
                for (const Json& p : list(from, key)) {
                    if (p.arr.size() != 2)
                        return false;
                    take(p.arr[0], p.arr[1]);
                }
                return true;
            };
            const auto& pos = list(*o, "pos");
            bool good = pos.size() == 2 && !bag.model.empty() && !bag.track.empty() &&
                        !bag.flag.empty() && !bag.clip.empty();
            if (good)
                bag.pos = { float(pos[0].n), float(pos[1].n) };
            good = good && pairs(*o, "search", [&](const Json& x, const Json& z) {
                bag.search.emplace_back(float(x.n), float(z.n));
            });
            good = good && pairs(*o, "say", [&](const Json& t, const Json& line) {
                bag.say.emplace_back(float(t.n), line.str());
            });
            good = good && pairs(*o, "fists", [&](const Json& from, const Json& to) {
                bag.fists.emplace_back(float(from.n), float(to.n));
            });
            if (const Json* brush = o->find("brush")) {
                bag.brushOf = text(*brush, "of");
                bag.brushFrom = float(number(*brush, "from", 0.0));
                bag.brushTo = float(number(*brush, "to", 0.0));
            }
            if (const Json* bed = o->find("bed")) {
                bag.hasBed = vec3Of(*bed, "pos", bag.bedAt);
                bag.bedYawDeg = float(number(*bed, "yaw", 0.0));
                good = good && bag.hasBed;
            }
            if (!good) {
                err = "sophia bag: needs model, track, flag, clip and pos [x,z]; search, say and "
                      "fists are lists of pairs, bed has a pos [x,y,z]";
                return false;
            }
        }
        if (const Json* o = soph->find("dive")) {
            SophDiveDef& dive = d.sophiaDive;
            dive.enabled = true;
            const std::pair<const char*, float*> all[] = {
                { "side", &dive.side },       { "behind", &dive.behind },     { "room", &dive.room },
                { "trailRoom", &dive.trailRoom }, { "pace", &dive.pace },     { "rise", &dive.rise },
                { "upAt", &dive.upAt },       { "breathes", &dive.breathes }, { "losesAt", &dive.losesAt },
                { "waits", &dive.waits },     { "beyond", &dive.beyond },
            };
            bool good = true;
            for (const auto& [key, value] : all) {
                *value = float(number(*o, key, double(*value)));
                good = good && *value > 0.f;
            }
            dive.answer = text(*o, "answer");
            dive.gone = strings(*o, "gone");
            if (const Json* w = o->find("wish")) {
                good = good && whenOf(*w, dive.wish);
                dive.trust = float(number(*w, "trust", 0.0));
                dive.again = int(number(*w, "again", double(dive.again)));
                dive.asks = strings(*w, "asks");
                dive.asksAgain = strings(*w, "asksAgain");
                dive.onYes = strings(*w, "yes");
                dive.onLater = strings(*w, "later");
            }
            const auto place = [](const Json& at, glm::vec2& p) {
                if (at.arr.size() != 2)
                    return false;
                p = { float(at.arr[0].num(0.0)), float(at.arr[1].num(0.0)) };
                return true;
            };
            for (const Json& l : list(*o, "lessons")) {
                DiveLessonDef t;
                t.id = text(l, "id");
                t.flag = text(l, "flag");
                t.holds = float(number(l, "holds", double(t.holds)));
                t.signs = strings(l, "signs");
                const Json *stand = l.find("stand"), *duck = l.find("duck");
                good = good && !t.id.empty() && !t.flag.empty() && t.holds > 0.f && t.signs.size() == 3 && stand && duck &&
                       place(*stand, t.stand) && place(*duck, t.duck);
                for (const Json& at : list(l, "round")) {
                    t.round.emplace_back();
                    good = good && place(at, t.round.back());
                }
                good = good && !t.round.empty();
                if (const Json* says = l.find("says"))
                    for (const std::string& beat : says->keys)
                        t.says[beat] = strings(*says, beat.c_str());
                if (const Json* hints = l.find("hints"))
                    for (const std::string& beat : hints->keys)
                        t.hints[beat] = text(*hints, beat.c_str());
                dive.lessons.push_back(std::move(t));
            }
            if (o->find("air")) {
                dive.air.clear();
                for (const Json& s : list(*o, "air"))
                    dive.air.push_back(float(s.num(0.0)));
            }
            good = good && !dive.air.empty() && dive.upAt < 1.f &&
                   std::all_of(dive.air.begin(), dive.air.end(), [](float s) { return s > 0.f; });
            if (!good) {
                err = "sophia dive: its distances and times are above 0, air is a list of seconds, wish says when, a lesson has "
                      "id, flag, stand and duck [x,z], round [[x,z]..] and three signs";
                return false;
            }
        }
        for (const Json& o : list(*soph, "tours")) {
            SophTourDef t;
            t.id = text(o, "id");
            t.label = text(o, "label");
            t.needs = strings(o, "needs");
            t.unless = strings(o, "unless");
            const bool box = vec3Of(o, "min", t.min) && vec3Of(o, "max", t.max);
            if (t.id.empty() || !box || !glm::all(glm::lessThan(t.min, t.max))) {
                err = "sophia tour '" + t.id + "' needs an id and a box (min, max: [x,y,z])";
                return false;
            }
            for (const Json& at : list(o, "stops")) {
                SophTourDef::Stop s;
                const auto& face = list(at, "face");
                s.line = text(at, "line");
                if (!vec3Of(at, "spot", s.spot) || face.size() != 2 || s.line.empty()) {
                    err = "sophia tour '" + t.id +
                          "': each stop needs spot [x,y,z], face [x,z] and a line";
                    return false;
                }
                s.face = { float(face[0].n), float(face[1].n) };
                s.near = float(number(at, "near", s.near));
                s.hold = float(number(at, "hold", s.hold));
                s.needs = strings(at, "needs");
                s.unless = strings(at, "unless");
                t.stops.push_back(std::move(s));
            }
            if (t.stops.empty()) {
                err = "sophia tour '" + t.id + "' has no stops";
                return false;
            }
            d.sophiaTours.push_back(std::move(t));
        }
        d.sophiaBedTaken = text(*soph, "bedTaken");
        if (const Json* l = soph->find("leans")) {
            d.sophiaLeans = { true, strings(*l, "needs"), float(number(*l, "after", 12.f)),
                              float(number(*l, "againMinutes", 4.f)), text(*l, "noticed"),
                              text(*l, "measure"), float(number(*l, "at", 0.f)) };
            if (const Json* lap = l->find("lap")) {
                d.sophiaLeans.lapNeeds = strings(*lap, "needs");
                d.sophiaLeans.lapAfter = float(number(*lap, "after", d.sophiaLeans.lapAfter));
            }
            const auto& all = d.sophiaChat.regard.measures;
            if (!d.sophiaLeans.measure.empty() &&
                std::none_of(all.begin(), all.end(), [&](const SophMeasureDef& m) { return m.id == d.sophiaLeans.measure; })) {
                err = "sophia leans: measure names one of the chat's measures";
                return false;
            }
        }
        if (const Json* k = soph->find("kissInitiation")) {
            d.sophiaKiss.enabled = true;
            d.sophiaKiss.action = text(*k, "action", d.sophiaKiss.action);
            d.sophiaKiss.needs = strings(*k, "needs");
            d.sophiaKiss.dusk = flagOf(*k, "dusk", false);
            d.sophiaKiss.near = float(number(*k, "near", d.sophiaKiss.near));
            d.sophiaKiss.message = text(*k, "message");
            d.sophiaKiss.voice = text(*k, "voice");
        }
        if (const Json* c = soph->find("call")) {
            GameData::Call& call = d.sophiaCall;
            call.near = float(number(*c, "near", 16.));
            call.far = float(number(*c, "far", 55.));
            call.min = float(number(*c, "minSeconds", call.min));
            call.max = float(number(*c, "maxSeconds", call.max));
            call.voiceNear = float(number(*c, "voiceNear", call.voiceNear));
            call.voiceFar = float(number(*c, "voiceFar", call.voiceFar));
            call.lines = strings(*c, "lines");
            call.unnamed = strings(*c, "unnamed");
            call.needs = strings(*c, "needs");
            call.needsUnnamed = strings(*c, "needsUnnamed");
            call.his = strings(*c, "his");
            if (call.unnamed.empty() || !(call.near >= 0.f && call.far > call.near) ||
                !(call.min > 0.f && call.max >= call.min) ||
                !(call.voiceNear > 0.f && call.voiceFar > call.voiceNear)) {
                err = "sophia call: needs unnamed lines, near < far, minSeconds <= maxSeconds and voiceNear < voiceFar";
                return false;
            }
        }
        if (const Json* init = soph->find("initiative")) {
            d.sophiaTalkMin = float(number(*init, "minSeconds", d.sophiaTalkMin));
            d.sophiaTalkMax = float(number(*init, "maxSeconds", d.sophiaTalkMax));
            d.sophiaTalkNear = float(number(*init, "near", d.sophiaTalkNear));
            d.sophiaMoods = strings(*init, "moods");
            if (const Json* tiers = init->find("tiers");
                tiers && tiers->type == Json::Type::Object) {
                for (size_t i = 0; i < tiers->keys.size(); ++i) {
                    const std::string& tier = tiers->keys[i];
                    const Json& v = tiers->arr[i];
                    if ((tier != "warm" && tier != "close" && tier != "inlove") ||
                        v.type != Json::Type::Object) {
                        err = "sophia initiative: tiers are objects named warm, close, inlove";
                        return false;
                    }
                    d.sophiaTierMoods[tier] = strings(v, "moods");
                    if (const Json* sat = v.find("seated"))
                        d.sophiaSeatedTierMoods[tier] = strings(*sat, "moods");
                }
            }
            if (const Json* sat = init->find("seated")) {
                d.sophiaSeatedMin = float(number(*sat, "minSeconds", d.sophiaSeatedMin));
                d.sophiaSeatedMax = float(number(*sat, "maxSeconds", d.sophiaSeatedMax));
                d.sophiaSeatedMoods = strings(*sat, "moods");
            }
        }
    }
    for (const Json& o : list(root, "regions")) {
        RegionDef r;
        r.id = text(o, "id");
        if (!vec3Of(o, "min", r.min) || !vec3Of(o, "max", r.max)) {
            err = "region '" + r.id + "': missing min/max";
            return false;
        }
        r.lit = material(o, "lit");
        r.unlit = material(o, "unlit");
        d.regions.push_back(std::move(r));
    }
    for (const Json& o : list(root, "moments")) {
        MomentDef m;
        m.id = text(o, "id");
        if (!vec3Of(o, "min", m.min) || !vec3Of(o, "max", m.max)) {
            err = "moment '" + m.id + "': missing min/max";
            return false;
        }
        m.needs = strings(o, "needs");
        m.unless = strings(o, "unless");
        if (!parseEffects(o, m.id, m.effects, err))
            return false;
        d.moments.push_back(std::move(m));
    }
    for (const Json& o : list(root, "marks")) {
        MarkDef m;
        if (!vec3Of(o, "center", m.center)) {
            err = "marks: missing center";
            return false;
        }
        m.half = number(o, "half", m.half);
        m.width = number(o, "width", m.width);
        const std::string shape = text(o, "shape", "cross");
        if (shape != "cross" && shape != "disk") {
            err = "marks: unknown shape '" + shape + "'";
            return false;
        }
        m.shape = shape == "disk" ? MarkDef::Shape::Disk : MarkDef::Shape::Cross;
        m.mat = material(o, "mat");
        d.marks.push_back(m);
    }
    if (const Json* a = root.find("audio"))
        parseAudio(*a, d.audio);
    for (const Json& o : list(root, "objectives")) {
        ObjectiveDef ob;
        ob.text = text(o, "text");
        ob.until = text(o, "until");
        ob.orElse = text(o, "or");
        ob.mission = text(o, "mission", "main");
        ob.hasMarker = vec3Of(o, "marker", ob.marker);
        d.objectives.push_back(std::move(ob));
    }
    for (const Json& o : list(root, "missions")) {
        MissionDef m;
        m.id = text(o, "id");
        m.title = text(o, "title", m.id);
        m.text = text(o, "text");
        m.unlock = text(o, "unlock");
        m.done = text(o, "done");
        d.missions.push_back(std::move(m));
    }
    for (const Json& o : list(root, "recipes")) {
        RecipeDef r;
        r.name = text(o, "name", "a meal");
        r.water = flagOf(o, "water", false);
        r.with = strings(o, "with");
        r.missing = text(o, "missing");
        r.pot = flagOf(o, "pot", false);
        r.simmer = number(o, "simmer", r.simmer);
        r.start = text(o, "start");
        r.ready = text(o, "ready");
        r.flag = text(o, "flag", r.flag);
        r.message = text(o, "message");
        r.leaves = text(o, "leaves");
        r.shared = text(o, "shared");
        r.voice = text(o, "voice");
        if (const Json* n = o.find("needs"); n && n->type == Json::Type::Object)
            for (size_t i = 0; i < n->keys.size(); ++i)
                r.needs[n->keys[i]] = int(n->arr[i].num(0));
        if (r.needs.empty()) {
            err = "recipe '" + r.name + "': needs at least one ingredient";
            return false;
        }
        d.recipes.push_back(std::move(r));
    }
    if (!crossCheck(d, err))
        return false;
    if (const std::string bad = unknownLine(root, d.audio.voices); !bad.empty()) {
        err = "'" + bad + "' names no voice line (audio.voices)";
        return false;
    }
    out = std::move(d);
    return true;
}

bool loadGameData(const std::string& path, GameData& out, std::string& err)
{
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        err = "cannot open '" + path + "'";
        return false;
    }
    std::string src;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        src.append(buf, n);
    std::fclose(f);
    if (!parseGameData(src, out, err)) {
        err = path + ": " + err;
        return false;
    }
    // the words of the voice lines stand beside the recordings
    const std::string beside = path.substr(0, path.find_last_of('/') + 1) + "audio/lines.json";
    if (std::ifstream in(beside); in) {
        const std::string all((std::istreambuf_iterator<char>(in)), {});
        Json lines;
        if (!Json::parse(all, lines, err)) {
            err = beside + ": " + err;
            return false;
        }
        if (const Json* list = lines.find("lines"))
            for (const Json& l : list->arr)
                out.audio.lines[text(l, "id")] = { text(l, "speaker"), text(l, "text") };
    }
    return true;
}

} // namespace vf::game
