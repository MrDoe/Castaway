// A scripted playthrough: VF_GAME_SCRIPT=<file>, one command per line. It
// drives the same per-frame input the keyboard does, with a fixed 60 Hz step,
// so a headless run (--game --smoke N) can prove a quest is completable on
// foot. The run ends with "game script: PASS" or "game script: FAIL line N"
// and the exit status follows. With VF_GAME_SCRIPT_GO_ON=1 it goes on after a
// failed step, to show all that is wrong in one run (it still fails).
//
//   walk X Z [TIMEOUT]     steer there on foot (jumps when stuck)
//   stroll X Z [TIMEOUT]   the same at a walk, never at a run
//   teleport X Y Z         move the feet (set-up only)
//   place X Y Z            put Sophia there (set-up only)
//   lookat X Y Z | NAME    aim the view at a point, or at a person's face (her layer)
//   choose PROMPT          pick this from a person's ring of choices (opens it if need be)
//   herneeds W F T C       Sophia's own water, food, tiredness and warmth, 0..1
//                          (expect her fine | NEED | water|food|tiredness|warmth LO HI)
//   stance CLIP | none     how she stands (expect stance CLIP|any|none)
//   gesture ID | none      her hands do this one again and again (expect gesture ID|none,
//                          expect face DEGREES: her face is turned to his,
//                          expect view DEGREES: his view rests near her face,
//                          expect eyes open | shut: as she lies in the sun)
//   screenshot             what F12 does (VF_SCREENSHOT_DIR)
//   snaplater N            the same, N frames on (mid-walk pictures)
//   order ACTION           ask Sophia to do it (expect log lines / wood N)
//   flag NAME              set a story flag
//   noflag NAME            clear a story flag
//   use                    press the use key
//   call                   press the call-Sophia key (V)
//   dig N                  N spade strokes
//   logs N                 carry N logs to split (expect logs N)
//   stroke SHARE           hold the tool at this share of a blow (-1: let go)
//   stage SHARE            hold a staged scene at this share of its time (-1: let go)
//   lap SHARE              hold her at this share of the way onto his lap (-1: let go)
//   straddle SHARE         hold her beach-towel -> mounted blend (-1: let go)
//   clock HH:MM [NIGHTS]   set the time of day, that many nights on (expect clock FROM TO)
//   searched SECONDS       he has been at this step for so long
//                          (expect help metres|way|none: what the compass shows)
//   menu ACTION            press a menu button (expect setting NAME on|off,
//                          menu guidance always|stuck|never, expect guidance X,
//                          expect renderer surfels|voxels|3dgs|hybrid,
//                          expect faces some|none, expect bounce current,
//                          menu splatsize X, expect splatsize X, expect
//                          fur on|off)
//   torch                  press the torch key
//   charge LAYER SECONDS   walk and jump straight at an animal; fails if the
//                          player gets onto it (or never reaches it)
//   talk [walking]         press the talk key (T), forward held or not
//                          (expect talkline on|off)
//   arrow up | down        with that line open: he sets off, he stops
//   say TEXT               he says it to Sophia, panel or not (VF_TEST_CHAT="")
//   reply JSON             what the model answers next; until then she thinks
//   voicelag SECONDS       her recordings are ready this much later
//   pauses on | off        she takes her time as in a real game (else a script goes without)
//                          (expect hush on|off: a silence at the fire)
//   sore SECONDS           a quarrel has stood between them for so long
//                          (expect quarrel none|open|sorry)
//   heard SECONDS TEXT     wait until she has said it, at most so long
//                          (expect chat|nochat TEXT, expect asked N, expect told TEXT:
//                          what the last request told the model; a reply that is no JSON
//                          is what she keeps of a talk that has come to rest,
//                          "kind: sentence": expect remembers WORD|nothing [SECONDS],
//                          expect unread|nounread TEXT: a line of it not thought over yet)
//   pause                  press the menu key (opens / closes the menu)
//   wait SECONDS
//   settle                 wait for a pending world reload
//   newgame                the menu's "New game" (follow with settle, use)
//   log                    print the player's position and the prompt
//   expect flag F | noflag F | near X Z R | height LO HI | prompt TEXT |
//          noprompt | stuck | nostuck (an item still buried in view) |
//          resource NAME MIN | nodig | screen NAME |
//          solid X Y Z | air X Y Z | material X Y Z M |
//          light X Y Z R | nolight X Y Z R   (a lamp shining within R) |
//          sophia sitting|standing|lying|up|faces X Z DEGREES|near M|at X Z R|moved M  (stance, distance, place, wander)
#include "app/app.hpp"
#include "app/game/player_work.hpp"

#include "app/ui/sun_time.hpp"
#include "game/dig.hpp"
#include "game/sophia_regard.hpp"

#include <spdlog/spdlog.h>

#include <cmath>
#include <fstream>
#include <sstream>

namespace vf {
namespace app {

namespace {

const char* screenName(GameScreen s)
{
    switch (s) {
    case GameScreen::Title: return "title";
    case GameScreen::Options: return "options";
    case GameScreen::Intro: return "intro";
    case GameScreen::Film: return "film";
    case GameScreen::Playing: return "playing";
    case GameScreen::Paused: return "paused";
    case GameScreen::ConfirmNew: return "confirm";
    case GameScreen::Win: return "win";
    case GameScreen::Note: return "note";
    case GameScreen::GameOver: return "gameover";
    case GameScreen::Rest: return "rest";
    case GameScreen::Inventory: return "bag";
    case GameScreen::Missions: return "book";
    case GameScreen::Slots: return "slots";
    case GameScreen::Choice: return "choice";
    }
    return "?";
}

// `help` in the test console: every command below, as it is typed.
struct ConsoleHelp {
    const char *group, *usage, *does;
};
constexpr ConsoleHelp kConsoleHelp[] = {
    { "Him", "teleport X Y Z", "put him there" },
    { "Him", "walk X Z [SECONDS]", "he walks there" },
    { "Him", "stroll X Z [SECONDS]", "the same, never at a run" },
    { "Him", "lookat X Y Z | NAME", "look at a point, or at a person's face (lookat sophia)" },
    { "Him", "needs WATER FOOD [TIREDNESS]", "his levels, 0 to 1" },
    { "Him", "climb up|down SECONDS", "at a trunk" },
    { "Him", "dive SECONDS", "under water" },
    { "Him", "rise SECONDS", "back up" },
    { "Him", "jump", "the space key" },
    { "Him", "charge ANIMAL SECONDS", "run straight at an animal" },
    { "Him", "faceanimal ANIMAL", "stand a step before an animal" },
    { "Things", "carry ITEM", "have it in the bag at once ('help carry' lists them)" },
    { "Things", "equip TOOL", "take a carried tool in the hand" },
    { "Things", "fill", "fill the bottle" },
    { "Things", "wood N", "N logs of firewood" },
    { "Things", "logs N", "N logs to split" },
    { "Things", "stones N", "N stones for the well" },
    { "Things", "rain N", "N bottles left in the rain barrel" },
    { "Things", "dig N", "N strokes of the tool" },
    { "Things", "tunnel X Y Z [SECONDS]", "he goes there and digs away what bars his way" },
    { "Things", "use", "the E key" },
    { "Things", "kiss", "the K key (lying beside her in the loft bed)" },
    { "Things", "drink", "the drink key" },
    { "Things", "meal", "the eat key" },
    { "Things", "roast", "the cob over the fire is brown at once" },
    { "Things", "torch", "the torch key" },
    { "Things", "call", "the key that calls Sophia" },
    { "Sophia", "order ACTION", "ask her to do it ('help order' lists them); 'order none' ends it" },
    { "Sophia", "chat say WORDS", "say it to her in the chat; *Hug her* is done, not said" },
    { "Sophia", "chat on|off", "as if the AI chat were there, or not" },
    { "Sophia", "chat mock JSON", "what the model answers from now on; without JSON it is asked again" },
    { "Sophia", "give ITEM", "give her something out of the bag" },
    { "Sophia", "choose PROMPT", "an entry of her ring" },
    { "Sophia", "herneeds WATER FOOD TIREDNESS WARMTH", "her levels, 0 to 1" },
    { "Sophia", "place X Y Z", "put her there" },
    { "Sophia", "spirit LEVEL", "0 desperate, 1 in good spirits" },
    { "Sophia", "feel", "what she thinks of him, in percent, and the last sentences noted" },
    { "Sophia", "feel MEASURE PERCENT", "set it: feel affection 85 (the hearts follow)" },
    { "Sophia", "memory", "what she remembers, numbered" },
    { "Sophia", "memory add [KIND] WORDS", "a new one: memory add He is afraid of sharks. (KIND: person, promise, open, broken, quarrel, together)" },
    { "Sophia", "memory forget NUMBER", "she forgets that one" },
    { "Sophia", "stance CLIP", "how she stands (stand_easy, stand_clasp, stand_hip, stand_wait); 'stance none' ends that" },
    { "Sophia", "gesture ID", "her hands do it again and again; 'gesture none' ends that" },
    { "Sophia", "herdive X Y Z YAWDEG PITCHDEG CLIP", "hold her there under water (dive, hover); 'herdive off' ends that" },
    { "Sophia", "smile LEVEL", "hold her smile, 0 to 1; 'smile none' ends that" },
    { "World", "clock HH:MM", "the time of day" },
    { "World", "taa on|off", "the smoothing of the picture over time" },
    { "World", "flag NAME", "set a story flag" },
    { "World", "noflag NAME", "clear a story flag" },
    { "World", "searched SECONDS", "so long he has looked for the next goal (240: the compass helps)" },
    { "World", "newgame", "start over: the running game is replaced" },
    { "World", "menu ACTION", "press a menu button" },
    { "World", "pause", "the menu key" },
    { "Pictures", "camera X Y Z TX TY TZ [TANHALF [ROLL]]", "look from there; 'camera off' goes back" },
    { "Pictures", "camera NAME LEFT UP AHEAD [TANHALF]", "look at that animal, or a person's face, from beside it" },
    { "Pictures", "screenshot", "what F12 does" },
    { "Pictures", "snaplater FRAMES", "a picture that many frames on" },
    { "Pictures", "stroke SHARE", "hold the tool at this share of a blow, -1 lets go" },
    { "Pictures", "lap SHARE", "hold her at this share of the way onto his lap, -1 lets go" },
    { "Pictures", "straddle SHARE", "hold her beach-towel -> mounted blend, -1 lets go" },
    { "Pictures", "sex SHARE", "hold the Ctrl+X sex phase (naked variant), -1 lets go" },
    { "Pictures", "stage SHARE", "hold a scene with her at this share of its time, -1 lets go" },
    { "Scripts", "wait SECONDS", "before the next command" },
    { "Scripts", "settle", "until the world has loaded" },
    { "Scripts", "log", "his place, her place and the prompt" },
    { "Scripts", "expect WHAT ...", "check something (expect flag NAME, expect prompt TEXT ...)" },
    { "Scripts", "await SECONDS WHAT ...", "wait until such a check holds" },
    { "Scripts", "run FILE", "the commands in a file" },
    { "Scripts", "help [COMMAND]", "this list, or one command" },
};

} // namespace

void App::gameConsoleHelp(const std::string& about)
{
    GameRuntime& g = m_game;
    const auto list = [&](const char* what, const std::vector<std::string>& ids) {
        std::string s = std::string(what) + ":";
        for (const std::string& id : ids)
            s += " " + id;
        g.consoleSay(s);
    };
    std::string group;
    bool any = false;
    for (const ConsoleHelp& h : kConsoleHelp) {
        const std::string usage = h.usage, name = usage.substr(0, usage.find(' '));
        if (!about.empty() && about != name)
            continue;
        any = true;
        if (about.empty() && group != h.group)
            g.consoleSay("-- " + (group = h.group));
        g.consoleSay("  " + usage + "  -  " + h.does);
    }
    if (!any)
        g.consoleSay("no command '" + about + "': 'help' lists them all");
    std::vector<std::string> ids;
    if (about == "order") {
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            ids.push_back(a.id);
        list("actions", ids);
    } else if (about == "carry" || about == "give" || about == "equip") {
        for (const vf::game::ItemDef& i : g.data.items)
            if (about != "equip" || !i.tool.empty())
                ids.push_back(i.id);
        list("items", ids);
    } else if (about == "choose") {
        for (const std::string& c : gamePersonChoices("sophia"))
            ids.push_back("'" + g.data.interactable(c)->prompt + "'");
        list("now", ids);
    } else if (about == "feel") {
        for (const vf::game::SophMeasureDef& m : g.data.sophiaChat.regard.measures)
            ids.push_back(m.id);
        list("measures", ids);
    }
}

// The test console: one line, script commands split by ';' (and `run FILE`
// for a whole script), run from this frame on, the game going on round them.
void App::gameConsoleRun(const std::string& line)
{
    GameRuntime& g = m_game;
    GameScript& s = g.script;
    g.consoleSay("> " + line);
    g.consoleToEnd = true;
    std::vector<GameScript::Step> steps;
    std::stringstream all(line);
    std::string part;
    while (std::getline(all, part, ';')) {
        const size_t a = part.find_first_not_of(" \t");
        if (a == std::string::npos)
            continue;
        part = part.substr(a);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back())))
            part.pop_back();
        if (part == "help" || part == "?" || part.rfind("help ", 0) == 0) {
            gameConsoleHelp(part.size() > 5 ? part.substr(part.find_first_not_of(' ', 4)) : std::string());
            // (a full log drops its oldest lines: find the start of the answer from its end)
            for (size_t i = g.consoleLog.size(); i-- > 0 && g.consoleShow < 0;)
                if (g.consoleLog[i] == "> " + line)
                    g.consoleShow = int(i);
            g.consoleToEnd = false;
            continue;
        }
        if (part.rfind("run ", 0) == 0) {
            std::ifstream in(part.substr(4));
            if (!in) {
                g.consoleSay("cannot open " + part.substr(4));
                return;
            }
            std::string l;
            for (int n = 1; std::getline(in, l); ++n) {
                if (const size_t hash = l.find('#'); hash != std::string::npos)
                    l.erase(hash);
                if (l.find_first_not_of(" \t\r") != std::string::npos)
                    steps.push_back({ n, l });
            }
        } else {
            steps.push_back({ 0, part });
        }
    }
    if (steps.empty())
        return;
    s = GameScript {};
    s.steps = std::move(steps);
    s.console = true;
}

bool App::gameLoadScript(const char* path)
{
    std::ifstream in(path ? path : "");
    if (!in) {
        spdlog::critical("game script: cannot open '{}'", path ? path : "");
        return false;
    }
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        if (const size_t hash = line.find('#'); hash != std::string::npos)
            line.erase(hash);
        if (line.find_first_not_of(" \t\r") != std::string::npos)
            m_game.script.steps.push_back({ n, line });
    }
    spdlog::info("game script: {} steps from '{}'", m_game.script.steps.size(), path);
    return true;
}

GameKeys App::gameScriptKeys(float dt)
{
    GameRuntime& g = m_game;
    GameScript& s = g.script;
    GameKeys keys;
    if (s.finished)
        return keys;
    if (s.at >= s.steps.size() && s.console) {
        s.finished = true;
        g.consoleSay("done");
        return keys;
    }
    if (s.at >= s.steps.size()) {
        s.finished = s.passed = true;
        g.quit = true;
        if (g.exitStatus != 0)
            spdlog::error("game script: FAIL, see above ({} steps)", s.steps.size());
        else
            spdlog::info("game script: PASS ({} steps)", s.steps.size());
        return keys;
    }
    const GameScript::Step step = s.steps[s.at];
    std::istringstream is(step.text);
    std::string cmd;
    is >> cmd;
    const glm::vec3 feet = g.player.pos;
    if (s.snapIn >= 0 && s.snapIn-- == 0)
        requestScreenshot(); // snaplater: whatever is going on now
    bool done = false;
    std::string failure;

    if (cmd == "walk" || cmd == "stroll") { // stroll: never at a run
        glm::vec2 target(0.f);
        float timeout = 30.f;
        is >> target.x >> target.y;
        if (!is)
            failure = cmd + " needs X Z";
        is >> timeout;
        const glm::vec2 d = target - glm::vec2(feet.x, feet.z);
        if (failure.empty() && glm::length(d) < 0.3f) {
            done = true;
        } else if (failure.empty() && s.elapsed > timeout) {
            failure = "did not arrive";
        } else if (failure.empty()) {
            m_camera.yaw = std::atan2(d.y, d.x);
            m_camera.pitch = 0.f;
            keys.move = { 0.f, 1.f };
            keys.run = cmd == "walk" && glm::length(d) > 2.5f;
            if (s.tick == 0)
                s.lastPos = { feet.x, feet.z };
            s.stuckFor += dt;
            if (s.stuckFor > 0.8f) {
                if (glm::distance(s.lastPos, glm::vec2(feet.x, feet.z)) < 0.2f)
                    keys.jump = true;
                s.lastPos = { feet.x, feet.z };
                s.stuckFor = 0.f;
            }
            if (g.player.inWater)
                keys.jump = true; // swim up and over the shore
        }
    } else if (cmd == "swim") { // swim X Y Z [SECONDS]: under water, feet to that point, as a diver who looks there
        glm::vec3 target(0.f);
        float timeout = 20.f;
        is >> target.x >> target.y >> target.z;
        if (!is)
            failure = "swim needs X Y Z";
        is >> timeout;
        const glm::vec3 d = target - feet;
        if (failure.empty() && glm::length(d) < 0.45f) {
            done = true;
        } else if (failure.empty() && s.elapsed > timeout) {
            failure = "did not arrive";
            spdlog::info("game script: he is at {:.2f} {:.2f} {:.2f}", feet.x, feet.y, feet.z);
        } else if (failure.empty()) {
            m_camera.yaw = std::atan2(d.z, d.x);
            m_camera.pitch = std::asin(glm::clamp(d.y / glm::length(d), -1.f, 1.f));
            keys.move = { 0.f, 1.f };
            keys.dive = feet.y + g.data.player.eye > g.data.player.waterLevel - 0.3f; // (it sinks him: only until the head is under)
        }
    } else if (cmd == "dive" || cmd == "rise") {
        // hold the dive key (or space) for SECONDS: the head goes under, or comes up
        float seconds = 0.f;
        is >> seconds;
        if (!is) {
            failure = cmd + " needs SECONDS";
        } else {
            (cmd == "dive" ? keys.dive : keys.jump) = true;
            done = s.elapsed >= seconds;
        }
    } else if (cmd == "teleport") {
        glm::vec3 p(0.f);
        is >> p.x >> p.y >> p.z;
        g.player = {};
        g.sitting = false; // put somewhere else, he is on his feet
        g.player.pos = p;
        m_camera.pos = g.player.eyePos(g.data.player);
        done = bool(is);
        if (!done)
            failure = "teleport needs X Y Z";
    } else if (cmd == "place") {
        glm::vec3 p(0.f);
        is >> p.x >> p.y >> p.z;
        done = bool(is) && m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size());
        if (done) {
            vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
            const glm::vec3 her = b.toWorld(b.rig.center);
            b.offset += glm::vec3(p.x - her.x, p.y - b.pivot.y - b.renderOffset().y, p.z - her.z);
            sophiaForgetWay();
        } else
            failure = "place needs X Y Z, and Sophia";
    } else if (cmd == "camera") {
        // camera X Y Z TX TY TZ [TANHALF [ROLLDEG]] | camera off
        std::string first;
        is >> first;
        if (first == "off") {
            g.shotCam = {};
            m_camera.roll = 0.f;
            done = true;
        } else if (!first.empty() && std::isalpha(static_cast<unsigned char>(first[0]))) {
            // beside an animal, as it is turned just now
            glm::vec3 by(0.f);
            GameRuntime::ShotCam c;
            is >> by.x >> by.y >> by.z;
            const bool whole = bool(is);
            is >> c.tanHalf;
            for (const vf::voxel::worldfile::WorldLayer& l : m_worldLayers)
                for (size_t k = 0; whole && l.name == first && k < m_microOccluders.size() && k < m_microBehaviours.size(); ++k)
                    if (m_microOccluders[k].layerFile == l.file && m_microBehaviours[k].active) {
                        const vf::voxel::MicroOccluder& o = m_microOccluders[k];
                        const vf::voxel::MicroBehaviour& b = m_microBehaviours[k];
                        c.at = 0.5f * (o.aabbMin + o.aabbMax) + b.renderOffset();
                        for (size_t j = 0; !b.rig.swims && j < b.rig.bones.size() && j < b.boneRot.size() && j < b.boneXform.size(); ++j)
                            if (b.rig.bones[j].name == "head") // (a person: her head, wherever it is)
                                c.at = b.toWorld(b.boneRot[j] * (b.rig.bones[j].a + glm::vec3(0.f, 0.06f, 0.f)) + b.boneXform[j]);
                        c.pos = c.at + b.rot * by;
                        c.on = done = true;
                        break;
                    }
            if (done)
                g.shotCam = c;
            else
                failure = "camera NAME needs LEFT UP AHEAD [TANHALF] of an animal that is there";
        } else {
            GameRuntime::ShotCam c;
            float roll = 0.f;
            c.pos.x = std::strtof(first.c_str(), nullptr);
            is >> c.pos.y >> c.pos.z >> c.at.x >> c.at.y >> c.at.z;
            done = bool(is);
            if (done && is >> c.tanHalf)
                is >> roll;
            c.roll = glm::radians(roll);
            c.on = true;
            if (done)
                g.shotCam = c;
            else
                failure = "camera needs X Y Z TX TY TZ [TANHALF [ROLLDEG]], or off";
        }
    } else if (cmd == "lookat") {
        glm::vec3 p(0.f);
        std::string who;
        is >> who;
        bool named = false;
        if (!who.empty() && (std::isalpha(static_cast<unsigned char>(who[0])) || who[0] == '_')) {
            // a person by her layer's name: her face, wherever she stands now
            for (const vf::voxel::worldfile::WorldLayer& l : m_worldLayers)
                if (l.name == who)
                    for (size_t k = 0; k < m_microOccluders.size(); ++k)
                        if (m_microOccluders[k].layerFile == l.file) {
                            const vf::voxel::MicroOccluder& o = m_microOccluders[k];
                            p = glm::vec3(0.5f * (o.aabbMin.x + o.aabbMax.x),
                                          glm::mix(o.aabbMin.y, o.aabbMax.y, 0.82f),
                                          0.5f * (o.aabbMin.z + o.aabbMax.z));
                            if (k < m_microBehaviours.size() && m_microBehaviours[k].active)
                                p += m_microBehaviours[k].renderOffset();
                            if (k < m_microBehaviours.size()) { // (lying, her head is not where it is as she stands)
                                const vf::voxel::MicroBehaviour& b = m_microBehaviours[k];
                                for (size_t j = 0; j < b.rig.bones.size() && j < b.boneRot.size() && j < b.boneXform.size(); ++j)
                                    if (b.rig.bones[j].name == "head")
                                        p = b.toWorld(b.boneRot[j] * (b.rig.bones[j].a + glm::vec3(0.f, 0.06f, 0.f)) + b.boneXform[j]);
                            }
                            named = true;
                        }
            if (!named)
                failure = "lookat: no one called " + who;
            is.clear();
        } else {
            std::istringstream again(who + " " + std::string(std::istreambuf_iterator<char>(is), {}));
            again >> p.x >> p.y >> p.z;
            if (!again)
                failure = "lookat needs X Y Z or a name";
        }
        const glm::vec3 d = p - (g.sitting ? m_camera.pos : g.player.eyePos(g.data.player));
        m_camera.yaw = std::atan2(d.z, d.x);
        m_camera.pitch = std::clamp(
            std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z)), -1.55f, 1.55f);
        // one frame to aim, so the next command sees the new target
        done = s.tick >= 1 && failure.empty();
    } else if (cmd == "choose") {
        // pick this (its prompt) from the person's choices, as E and a click do
        std::string arg;
        std::getline(is >> std::ws, arg);
        if (g.screen != GameScreen::Choice && !g.targetPerson.empty())
            g.choices = gamePersonChoices(g.targetPerson);
        std::string id;
        for (const std::string& c : g.choices)
            if (const vf::game::InteractDef* it = g.data.interactable(c); it && it->prompt == arg)
                id = c;
        done = !id.empty();
        if (done) {
            g.screen = GameScreen::Choice;
            gameMenu("choose " + id);
        } else {
            failure = "no such choice: " + arg;
        }
    } else if (cmd == "kiss") {
        keys.kiss = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "use") {
        keys.use = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "swell") { // swell SECONDS: breathes with it, as the lesson asks
        float seconds = 0.f;
        is >> seconds;
        keys.use = sophiaLessonSwell() > 0.f;
        done = s.elapsed >= seconds;
    } else if (cmd == "jump") {
        keys.jump = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "call") {
        keys.call = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "charge") {
        std::string layer;
        float seconds = 0.f;
        is >> layer >> seconds;
        size_t animal = m_microOccluders.size();
        for (size_t i = 0; i < m_microOccluders.size(); ++i)
            if (m_microOccluders[i].layerFile.starts_with("micro/" + layer + "."))
                animal = i;
        glm::vec3 lo, hi;
        if (!is || !microWorldBounds(animal, lo, hi)) {
            failure = "charge needs the micro layer of an animal and a time";
        } else {
            const glm::vec3 to = 0.5f * (lo + hi) - feet;
            if (s.tick == 0)
                s.closest = 1e9f;
            s.closest = std::min(s.closest, glm::length(glm::vec2(to.x, to.z)));
            m_camera.yaw = std::atan2(to.z, to.x);
            m_camera.pitch = 0.f;
            keys.move = { 0.f, 1.f };
            keys.jump = s.tick % 50 == 25;
            if (microAnimalAt(animal, feet + glm::vec3(0.f, 0.5f, 0.f)))
                failure = "walked onto the animal";
            done = s.elapsed >= seconds;
            if (done && s.closest > 1.2f)
                failure = "never reached the animal";
        }
    } else if (cmd == "faceanimal") {
        // stand a step away from an animal (a micro layer) and look at it
        std::string layer;
        is >> layer;
        size_t animal = m_microOccluders.size();
        for (size_t i = 0; i < m_microOccluders.size(); ++i)
            if (m_microOccluders[i].layerFile.starts_with("micro/" + layer + "."))
                animal = i;
        glm::vec3 lo, hi;
        if (!is || !microWorldBounds(animal, lo, hi)) {
            failure = "faceanimal needs the micro layer of an animal";
        } else {
            const glm::vec3 mid = 0.5f * (lo + hi);
            g.player = {};
            g.player.pos = glm::vec3(mid.x - 1.4f, lo.y + 0.2f, mid.z);
            m_camera.pos = g.player.eyePos(g.data.player);
            const glm::vec3 d = mid - m_camera.pos;
            m_camera.yaw = std::atan2(d.z, d.x);
            m_camera.pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
            done = true;
        }
    } else if (cmd == "sawn") { // sawn X Z: the tree of the wood nearest to there is down and cut into logs
        glm::vec2 at(0.f);
        is >> at.x >> at.y;
        const vf::game::WoodTree* near = nullptr;
        for (const vf::game::WoodTree& t : g.wood)
            if (!near || glm::distance(glm::vec2(t.foot.x, t.foot.z), at) < glm::distance(glm::vec2(near->foot.x, near->foot.z), at))
                near = &t;
        done = is && near && gameSawnTree(near->id);
        if (!done)
            failure = "sawn needs a place in the wood where a tree stands";
    } else if (cmd == "pit") { // pit X Z: the outhouse's pit is dug there
        glm::vec2 at(0.f);
        is >> at.x >> at.y;
        done = bool(is);
        if (done) {
            g.state.hasPit = true;
            g.state.houseLogs = 0;
            g.state.pit = { vf::game::cellOf({ at.x, terrainTopAt(at.x, at.y), at.y }), 0.f };
            g.state.flags.insert(g.data.outhouse.wanted);
            g.state.flags.insert("done:outhouse_pit");
        } else
            failure = "pit needs X Z";
    } else if (cmd == "stones") {
        int n = -1;
        is >> n;
        done = n >= 0;
        if (done)
            g.state.stones = n;
        else
            failure = "stones needs a count";
    } else if (cmd == "rain") {
        int n = -1;
        is >> n;
        done = n > 0 && n <= g.data.rain.bottles;
        if (done)
            g.state.rainDrawn = g.data.rain.bottles - n;
        else
            failure = "rain needs a count from 1 to what the barrel holds";
    } else if (cmd == "carry") {
        // takes an item at once, without the walk to it and the reload of the
        // micro objects that a real pickup costs
        std::string id;
        is >> id;
        std::vector<vf::game::Effect> ignored;
        done = g.data.item(id) != nullptr;
        if (done)
            g.state.collect(g.data, id, ignored);
        else
            failure = "carry needs an item of the game";
    } else if (cmd == "fill") {
        g.state.bottleFull = g.state.has("item:bottle");
        done = true;
    } else if (cmd == "equip") {
        std::string id;
        is >> id;
        done = gameEquip(id);
        if (!done)
            failure = "equip needs a tool that is carried";
    } else if (cmd == "roast") {
        // the cob over the fire is brown at once
        done = g.roastT >= 0.f;
        g.roastT = std::max(g.roastT, 0.9f + g.data.fire.roast.seconds);
        if (!done)
            failure = "roast needs a cob held over the fire (meal)";
    } else if (cmd == "stroke") {
        // holds the tool at this share of a blow (0 ready, 0.35 raised, 0.55
        // struck); below 0 lets go again
        is >> g.heldStroke;
        done = bool(is);
        if (!done)
            failure = "stroke needs a share of the blow, or -1";
    } else if (cmd == "stage") {
        // holds a staged scene at this share of its time once it runs; below 0 lets go
        is >> g.heldKiss;
        done = bool(is);
        if (!done)
            failure = "stage needs a share of its time, or -1";
    } else if (cmd == "lap") { // holds her on the way down onto his lap; below 0 lets go
        is >> g.heldLap;
        done = bool(is);
        if (!done)
            failure = "lap needs a share of the way, or -1";
    } else if (cmd == "straddle") { // pins her beach-towel -> mounted blend; below 0 lets go
        is >> g.heldStraddle;
        done = bool(is);
        if (!done)
            failure = "straddle needs a share of the way, or -1";
    } else if (cmd == "sex") { // pins the Ctrl+X sex phase; below 0 lets go
        is >> g.heldSex;
        done = bool(is);
        if (!done)
            failure = "sex needs a share of the phase, or -1";
    } else if (cmd == "searched") { // so long he has been at the step shown first
        is >> g.goalWatch.seconds;
        done = bool(is);
        if (!done)
            failure = "searched needs seconds";
    } else if (cmd == "trust") { // trust ANIMAL 0..1: what it thinks of him (1: tame)
        std::string layer;
        float v = -1.f;
        is >> layer >> v;
        done = v >= 0.f && v <= 1.f && g.data.animals.find(layer);
        if (done)
            g.state.animals[layer].trust = v;
        else
            failure = "trust needs an animal of game.json and 0..1";
    } else if (cmd == "hay") { // hay N: handfuls in his bag
        int n = -1;
        is >> n;
        done = n >= 0;
        if (done)
            g.state.hay = n;
        else
            failure = "hay needs a count";
    } else if (cmd == "logs") { // logs N [whole]: logs to split, in the bag, or to build with
        int n = -1;
        std::string whole;
        is >> n >> whole;
        done = n >= 0;
        if (done)
            g.state.rounds = n, g.state.trunks = whole == "whole" ? n : 0;
        else
            failure = "logs needs a count";
    } else if (cmd == "wood") {
        int n = -1;
        is >> n;
        done = n >= 0;
        if (done)
            g.state.wood = n;
        else
            failure = "wood needs a count";
    } else if (cmd == "smile") { // smile LEVEL | none: her face keeps it
        std::string how;
        is >> how;
        m_sophiaSmileHeld = how == "none" ? -1.f : float(std::atof(how.c_str()));
        done = !how.empty();
    } else if (cmd == "gesture") { // gesture ID | none: her hands do this again and again
        std::string id;
        is >> id;
        g.mind.gestureClock = 0.f;
        g.mind.gestureOnly = id == "none" ? "" : id;
        done = id == "none" || std::any_of(g.data.sophiaGestures.begin(), g.data.sophiaGestures.end(),
                                           [&](const vf::game::SophGestureDef& d) { return d.id == id; });
        if (!done)
            failure = "no such gesture";
    } else if (cmd == "stance") { // stance CLIP | none: she stands like that as long as she stands
        std::string id;
        is >> id;
        g.mind.stand.only = id == "none" ? "" : id;
        g.mind.stand.left = 0.f;
        done = !id.empty();
    } else if (cmd == "herdive") { // herdive X Y Z YAWDEG PITCHDEG CLIP | off: holds her there under water
        done = sophiaHoldDive(is);
        if (!done)
            failure = "herdive needs X Y Z YAWDEG PITCHDEG CLIP, or off, and Sophia";
    } else if (cmd == "herneeds") {
        // herneeds WATER FOOD TIREDNESS WARMTH: Sophia's
        vf::game::SophiaBody her = g.state.her; // (her spirits stay: `spirit`)
        is >> her.water >> her.fed >> her.tired >> her.warmth;
        done = bool(is);
        if (done)
            g.state.her = her;
        else
            failure = "herneeds wants four levels from 0 to 1: water, food, tiredness, warmth";
    } else if (cmd == "needs") {
        // needs WATER FOOD [TIREDNESS]
        float thirst = 0.f, hunger = 0.f, tired = 0.f;
        is >> thirst >> hunger;
        done = bool(is);
        if (done && is >> tired)
            g.state.tired = std::clamp(tired, 0.f, 1.f);
        if (done) {
            g.state.thirst = std::clamp(thirst, 0.f, 1.f);
            g.state.hunger = std::clamp(hunger, 0.f, 1.f);
        } else {
            failure = "needs wants two levels from 0 to 1";
        }
    } else if (cmd == "drink") {
        keys.drink = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "meal") {
        keys.meal = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "climb") {
        // hold forward (or, with "down", back) for the given seconds
        std::string way;
        float seconds = 0.f;
        is >> way >> seconds;
        keys.move = { 0.f, way == "down" ? -1.f : 1.f };
        done = s.elapsed >= seconds;
    } else if (cmd == "torch") {
        keys.torch = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "pause") {
        keys.pause = s.tick == 1;
        done = s.tick >= 2;
    } else if (cmd == "blocked") {
        // blocked X Z: logs what stands in the body's way, feet as high as now, between here and there
        glm::vec2 to(0.f);
        is >> to.x >> to.y;
        done = bool(is);
        if (!done)
            failure = "blocked needs X Z";
        const vf::voxel::SolidTest solid = gameSolid(feet);
        const float r = g.data.player.radius, V = vf::voxel::VOXEL;
        std::map<std::string, std::pair<int, glm::vec2>> by; // what: cells, lowest and highest over the feet
        for (float s = 0.f; done && s <= 1.f; s += 0.02f) {
            const glm::vec2 at = glm::mix(glm::vec2(feet.x, feet.z), to, s);
            by.clear();
            for (float y = feet.y + 0.05f; y < feet.y + g.data.player.height; y += V)
                for (float x = at.x - r + 0.01f; x <= at.x + r; x += 0.098f)
                    for (float z = at.y - r + 0.01f; z <= at.y + r; z += 0.098f) {
                        const glm::vec3 p(x, y, z);
                        if (!solid(p))
                            continue;
                        std::string what = m_sea.solidAt(p) && p.y < -0.9f ? "sea bed" : "";
                        if (what.empty() && worldSolidAt(p)) {
                            const auto cell = gameCellQuery()(vf::game::cellOf(p).x, vf::game::cellOf(p).y, vf::game::cellOf(p).z);
                            what = (cell.object ? "object mat " : "ground mat ") + std::to_string(cell.mat);
                        }
                        for (size_t i = 0; what.empty() && i < m_microFields.size(); ++i)
                            if (microFieldSolidAt(i, p) || microAnimalAt(i, p))
                                what = m_microOccluders[i].layerFile;
                        auto& [n, span] = by.try_emplace(what, 0, glm::vec2(99.f, -99.f)).first->second;
                        ++n;
                        span = { std::min(span.x, y - feet.y), std::max(span.y, y - feet.y) };
                    }
            if (!by.empty()) {
                for (const auto& [what, n] : by)
                    spdlog::info("game script: blocked at {:.2f} {:.2f} (feet {:.2f} {:.2f} {:.2f}) by '{}': {} samples, {:.2f} to {:.2f} m over the feet",
                                 at.x, at.y, feet.x, feet.y, feet.z, what, n.first, n.second.x, n.second.y);
                break;
            }
        }
        if (done && by.empty())
            spdlog::info("game script: the way to {:.2f} {:.2f} is free at this height", to.x, to.y);
    } else if (cmd == "tunnel") {
        // tunnel X Y Z [SECONDS]: his feet to that point on foot; whatever ground bars his body he
        // looks at and digs away, as a player does. Fails too when the way is dug and he still stands.
        glm::vec3 to(0.f);
        float timeout = 240.f;
        is >> to.x >> to.y >> to.z;
        if (!is)
            failure = "tunnel needs X Y Z";
        is >> timeout;
        const glm::vec3 d = to - feet;
        const float flat = glm::length(glm::vec2(d.x, d.z));
        if (failure.empty() && flat < 0.35f) {
            done = true;
            spdlog::info("game script: through after {} strokes and {:.0f} s (at {:.2f} {:.2f} {:.2f})", s.count,
                         s.elapsed, feet.x, feet.y, feet.z);
        } else if (failure.empty() && s.elapsed > timeout) {
            failure = "did not get through";
        } else if (failure.empty()) {
            const vf::voxel::SolidTest solid = gameSolid(feet);
            const glm::vec3 on = d / flat, eye = m_camera.pos;
            const float r = g.data.player.radius;
            glm::vec3 bar(0.f);
            float nearest = 1e9f;
            for (float a = 0.1f; a < 0.65f && nearest > 1e8f; a += 0.1f)
                for (float y = 0.06f; y < g.data.player.height + 0.05f; y += 0.095f)
                    for (float x = -r; x <= r + 1e-3f; x += r / 3.f)
                        for (float z = -r; z <= r + 1e-3f; z += r / 3.f) {
                            const glm::vec3 p = feet + on * a + glm::vec3(x, y, z);
                            const float far = glm::distance(p, eye);
                            if (far < nearest && solid(p))
                                nearest = far, bar = p;
                        }
            const bool barred = nearest < 1e8f;
            const glm::vec3 look = barred ? bar - eye : glm::vec3(on.x, 0.f, on.z);
            m_camera.yaw = std::atan2(look.z, look.x);
            m_camera.pitch = std::atan2(look.y, glm::length(glm::vec2(look.x, look.z)));
            if (barred && g.digCooldown <= 0.f && s.tick % 2) { // (looks there first)
                keys.dig = true;
                ++s.count;
            }
            if (!barred)
                keys.move = { 0.f, 1.f };
            if (barred || glm::distance(s.lastPos, glm::vec2(feet.x, feet.z)) > 0.05f) {
                s.lastPos = { feet.x, feet.z };
                s.stuckFor = 0.f;
            } else if ((s.stuckFor += dt) > 3.f)
                failure = "stuck, though the way is dug";
        }
    } else if (cmd == "dig") {
        int n = 1;
        is >> n;
        if (g.digCooldown <= 0.f && s.count < n) {
            keys.dig = true;
            ++s.count;
        }
        done = s.count >= n && !keys.dig && g.digCooldown <= 0.f;
    } else if (cmd == "wait") {
        float t = 0.f;
        is >> t;
        done = s.elapsed >= t;
    } else if (cmd == "menu") {
        std::string action;
        std::getline(is >> std::ws, action);
        done = gameMenu(action);
        if (!done)
            failure = "no such menu action on this screen";
    } else if (cmd == "talk") {
        std::string how;
        is >> how;
        keys.talk = s.tick == 0;
        keys.move.y = how == "walking" ? 1.f : 0.f;
        done = s.tick >= 1;
    } else if (cmd == "arrow") {
        std::string way;
        is >> way;
        keys.arrowUp = way == "up";
        keys.arrowDown = way == "down";
        done = keys.arrowUp || keys.arrowDown;
        if (!done)
            failure = "arrow needs up or down";
    } else if (cmd == "say") {
        std::string words;
        std::getline(is >> std::ws, words);
        done = g.talkLine ? gameTalkLineSay(words) : sophiaHears(words);
        if (!done)
            failure = "say needs a text, and somebody to talk to (VF_TEST_CHAT)";
    } else if (cmd == "reply") {
        std::string json;
        std::getline(is >> std::ws, json);
        g.talk.canned.push_back(json);
        done = true;
    } else if (cmd == "voicelag") {
        is >> g.talk.voiceLag;
        done = bool(is);
        if (!done)
            failure = "voicelag needs SECONDS";
    } else if (cmd == "pauses") { // she takes her time as in a real game: on | off
        std::string arg;
        is >> arg;
        g.paced = arg == "on";
        done = arg == "on" || arg == "off";
        if (!done)
            failure = "pauses needs on or off";
    } else if (cmd == "taa") { // the smoothing over time: on | off
        std::string arg;
        is >> arg;
        done = arg == "on" || arg == "off";
        if (done)
            requestTaaEnabled(arg == "on");
        else
            failure = "taa needs on or off";
    } else if (cmd == "sore") { // their quarrel has stood between them for so long, with him near her
        is >> g.mind.quarrelFor;
        done = bool(is);
        if (!done)
            failure = "sore wants seconds";
    } else if (cmd == "heard") {
        float within = 0.f;
        std::string words;
        is >> within;
        std::getline(is >> std::ws, words);
        for (const auto& [who, line] : g.chatLog)
            done = done || (who == "Sophia" && line.find(words) != std::string::npos);
        if (words.empty())
            failure = "heard needs SECONDS TEXT";
        else if (!done && s.elapsed > within)
            failure = "she has not said it";
    } else if (cmd == "clock") {
        std::string at;
        float hours = 0.f;
        is >> at;
        done = parseSunTime(at.c_str(), hours);
        if (done) {
            g.state.clock = hours;
            if (hours < g.data.clock.start && g.data.clock.morning >= 0.f)
                g.state.nights = std::max(g.state.nights, 1); // a morning is a later day's
            if (int nights = 0; is >> nights)
                g.state.nights = nights;
            gameApplyClock();
        } else {
            failure = "clock needs HH:MM";
        }
    } else if (cmd == "newgame") {
        gameNewGame();
        done = true;
    } else if (cmd == "flag") {
        // set a story flag (to start a check part-way into the story)
        std::string name;
        is >> name;
        g.state.flags.insert(name);
        done = !name.empty();
        if (!done)
            failure = "flag needs a name";
    } else if (cmd == "noflag") {
        // clear a story flag for a later check part of the scenario
        std::string name;
        is >> name;
        g.state.flags.erase(name);
        done = !name.empty();
        if (!done)
            failure = "noflag needs a name";
    } else if (cmd == "chat") {
        // chat on | off: as if the AI chat were there or not; chat say WORDS:
        // what he says to her in it (VF_TEST_CHAT_REPLY or a server answers)
        std::string arg;
        is >> arg;
        if (arg == "say") {
            std::string line;
            std::getline(is >> std::ws, line);
            if (s.tick == 0) {
                g.chatting = true;
                if (!sophiaHears(line))
                    failure = "she cannot be talked to";
            }
            done = s.tick > 1 && !g.talk.waiting && g.talk.whole && g.talk.sentences.empty();
        } else if (arg == "mock") { // instead of asking the model (nothing: ask it again)
            std::getline(is >> std::ws, g.chatMock);
            done = true;
        } else {
            g.chatForced = arg == "on";
            done = arg == "on" || arg == "off";
            if (!done)
                failure = "chat needs on, off, say WORDS or mock JSON";
        }
    } else if (cmd == "spirit") {
        is >> g.state.her.spirit; // hers: 0 = despair, 1 = good
        done = bool(is);
        if (!done)
            failure = "spirit needs 0..1";
    } else if (cmd == "feel") {
        const vf::game::SophRegardDef& def = g.data.sophiaChat.regard;
        std::string id;
        float percent = -1.f;
        is >> id >> percent;
        const bool known = std::any_of(def.measures.begin(), def.measures.end(),
                                       [&](const vf::game::SophMeasureDef& m) { return m.id == id; });
        if (known && percent >= 0.f && percent <= 100.f)
            g.state.regard.levels[id] = percent;
        done = id.empty() || (known && percent >= 0.f && percent <= 100.f);
        if (!done)
            failure = "feel alone, or feel MEASURE 0..100";
        for (const vf::game::SophMeasureDef& m : def.measures) {
            const std::string line = m.id + " " +
                std::to_string(int(vf::game::regardLevel(def, g.state.regard, m.id) + 0.5f)) + " %";
            spdlog::info("game script: {}", line);
            g.consoleSay("  " + line);
        }
        const auto& notes = g.state.regard.notes;
        for (size_t i = notes.size() > 8 ? notes.size() - 8 : 0; i < notes.size(); ++i) {
            char by[24];
            std::snprintf(by, sizeof(by), "%+.1f %%", double(notes[i].points));
            g.consoleSay("  " + notes[i].kind + " " + by + ": " + notes[i].words);
        }
    } else if (cmd == "memory") { // what she remembers: seen, added to, forgotten
        std::string what, words;
        is >> what;
        std::getline(is, words);
        done = true;
        if (what == "add") {
            failure = vf::game::addMemory(g.state.sophiaMemory, words, g.state.hoursLived());
        } else if (what == "forget") {
            if (!vf::game::forgetMemory(g.state.sophiaMemory, std::atoi(words.c_str())))
                failure = "memory forget NUMBER: 'memory' shows the numbers";
        } else if (!what.empty()) {
            failure = "memory alone, memory add [KIND] WORDS, or memory forget NUMBER";
        }
        done = failure.empty();
        if (done && !what.empty())
            gameSave();
        if (done)
            for (const std::string& line : vf::game::memoryLines(g.state.sophiaMemory, g.state.hoursLived())) {
                spdlog::info("game script: memory {}", line);
                g.consoleSay("  " + line);
            }
    } else if (cmd == "give") {
        std::string id;
        is >> id;
        gameGive(id);
        done = !id.empty();
    } else if (cmd == "order") {
        // what she would be asked to do (game.json sophia.actions)
        std::string id;
        is >> id;
        if (id == "none") // whatever she was asked: she has her own way again
            g.mind.order = id;
        else
            sophiaOrder(id);
        done = !id.empty();
        if (!done)
            failure = "order needs an action id";
    } else if (cmd == "snaplater") {
        is >> s.snapIn; // a picture N frames on, taken while later steps run
        done = bool(is);
        if (!done)
            failure = "snaplater needs FRAMES";
    } else if (cmd == "screenshot") {
        // what F12 does (VF_SCREENSHOT_DIR), at full resolution: the step ends
        // once the picture is saved, so the next step is not in it
        if (s.tick == 0)
            requestScreenshot();
        done = s.tick >= 1 && !m_screenshotPending && m_shotSettle == 0 && !m_shotFullRes;
    } else if (cmd == "settle") {
        done = !g.reloadPending && g.worldReady && s.tick >= 10;
    } else if (cmd == "log") {
        spdlog::info("game script: at {:.2f} {:.2f} {:.2f} screen {} prompt \"{}\"",
                     feet.x, feet.y, feet.z, screenName(g.screen), g.prompt);
        spdlog::info("game script: his soles at {:.2f}, the ground drawn there {:.2f}", g.soleY,
                     terrainTopAt(feet.x, feet.z));
        spdlog::info("game script: the sea at {:.1f} {:.1f}, {:.1f} m away, {:.0f} % of it comes in{}", g.ears.shore.x,
                     g.ears.shore.y, glm::distance(g.ears.shore, glm::vec2(m_camera.pos.x, m_camera.pos.z)),
                     100.f * g.ears.outdoors, g.ears.wayOut ? " by an open door" : "");
        // where she stands (the middle of her box, posed and moved), for checks like "after the bed"
        if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size()) &&
            m_sophiaMicro < int(m_microOccluders.size())) {
            const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
            const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) +
                                  m_microBehaviours[size_t(m_sophiaMicro)].renderOffset();
            spdlog::info("game script: room echo {:.2f} for {:.2f} s, shelter {:.2f}, her voice behind walls {:.2f}",
                         g.ears.room.echo, g.ears.room.seconds, g.ears.room.shelter, g.ears.herWall);
            spdlog::info("game script: she is at {:.2f} {:.2f} {:.2f} (box bottom {:.2f})", her.x, her.y,
                         her.z, oc.aabbMin.y + m_microBehaviours[size_t(m_sophiaMicro)].renderOffset().y);
        }
        if (s.console) {
            char at[160];
            std::snprintf(at, sizeof(at), "at %.2f %.2f %.2f, screen %s, prompt \"%s\"", feet.x,
                          feet.y, feet.z, screenName(g.screen), g.prompt.c_str());
            g.consoleSay(at);
        }
        done = true;
    } else if (cmd == "expect" || cmd == "await") {
        std::string what, arg;
        float window = 0.f; // await SECONDS WHAT: until it holds, at the latest then
        if (cmd == "await")
            is >> window;
        is >> what;
        bool ok = false;
        if (what == "flag" || what == "noflag") {
            is >> arg;
            ok = g.state.has(arg) == (what == "flag");
        } else if (what == "near") {
            glm::vec2 c(0.f);
            float r = 0.f;
            is >> c.x >> c.y >> r;
            ok = glm::distance(c, glm::vec2(feet.x, feet.z)) <= r;
        } else if (what == "height") {
            float lo = 0.f, hi = 0.f;
            is >> lo >> hi;
            ok = feet.y >= lo && feet.y <= hi;
        } else if (what == "prompt") {
            std::getline(is >> std::ws, arg);
            ok = !arg.empty() && g.prompt.find(arg) != std::string::npos;
        } else if (what == "choice") {
            std::getline(is >> std::ws, arg);
            ok = false;
            for (const std::string& c : g.targetPerson.empty() ? std::vector<std::string>()
                                                               : gamePersonChoices(g.targetPerson))
                if (const vf::game::InteractDef* it = g.data.interactable(c))
                    ok = ok || it->prompt == arg;
        } else if (what == "choices") { // exactly so many in her ring
            int n = -1;
            is >> n;
            ok = !g.targetPerson.empty() && int(gamePersonChoices(g.targetPerson).size()) == n;
        } else if (what == "nochoice") {
            std::getline(is >> std::ws, arg);
            ok = true;
            for (const std::string& c : g.targetPerson.empty() ? std::vector<std::string>()
                                                               : gamePersonChoices(g.targetPerson))
                if (const vf::game::InteractDef* it = g.data.interactable(c))
                    ok = ok && it->prompt != arg;
        } else if (what == "sex") { // the Ctrl+X phase is up (and the naked variant with it)
            ok = g.sexPhase > 0.5f && g.sexNaked && g.state.has("bed:naked");
        } else if (what == "bedkiss" || what == "nobedkiss") {
            ok = (g.bedKiss.t >= 0.f) == (what == "bedkiss");
        } else if (what == "close") { // a moment close with her is on: kiss, hug, arm
            is >> arg;
            ok = g.staging && g.stagingKind == vf::game::stageKindOf(arg);
        } else if (what == "apart") {
            ok = !g.staging;
        } else if (what == "noprompt") {
            ok = g.prompt.empty();
        } else if (what == "stuck" || what == "nostuck") {
            ok = g.hint.empty() == (what == "nostuck");
        } else if (what == "resource") {
            int min = 0;
            is >> arg >> min;
            const auto it = g.state.resources.find(arg);
            ok = it != g.state.resources.end() && it->second >= min;
        } else if (what == "clock") {
            std::string from, to;
            float lo = 0.f, hi = 0.f;
            is >> from >> to;
            ok = parseSunTime(from.c_str(), lo) && parseSunTime(to.c_str(), hi) &&
                 g.state.clock >= lo - 1e-3f && g.state.clock <= hi + 1e-3f;
            if (!ok) {
                char now[8] = "";
                formatSunTime(g.state.clock, now, sizeof(now));
                spdlog::info("game script: it is {}", now);
            }
        } else if (what == "arms") { // "expect arms METRES": no arm was deeper in a body since this was last asked
            float most = 0.f;
            is >> most;
            ok = bool(is) && m_armsDeepest <= most;
            spdlog::info("game script: the deepest an arm was in a body: {:.0f} mm", double(m_armsDeepest * 1000.f));
            m_armsDeepest = 0.f;
        } else if (what == "tired") { // "expect tired LOW HIGH"
            float lo = 0.f, hi = 0.f;
            is >> lo >> hi;
            ok = bool(is) && g.state.tired >= lo && g.state.tired <= hi;
        } else if (what == "hint") {
            std::getline(is >> std::ws, arg);
            ok = !arg.empty() && g.hint.find(arg) != std::string::npos;
            if (!ok)
                spdlog::info("game script: hint \"{}\", prompt \"{}\"", g.hint, g.prompt);
        } else if (what == "mission") { // the one he follows
            is >> arg;
            ok = g.state.trackedMission(g.data) == arg;
        } else if (what == "rain" || what == "bottle") { // bottles left; full or empty
            is >> arg;
            ok = what == "bottle" ? arg == (g.state.bottleFull ? "full" : "empty")
                                  : arg == std::to_string(g.state.rainLeft(g.data));
            if (!ok)
                spdlog::info("game script: {} left in the rain barrel, his bottle is {}",
                             g.state.rainLeft(g.data), g.state.bottleFull ? "full" : "empty");
        } else if (what == "stones") {
            int n = -1;
            is >> n;
            ok = g.state.stones == n;
            if (!ok)
                spdlog::info("game script: {} stones", g.state.stones);
        } else if (what == "said") {
            std::getline(is >> std::ws, arg);
            for (const std::vector<GameMessage>* list : { &g.messages, &g.said }) // written or spoken
                for (const GameMessage& m : *list)
                    ok = ok || m.text.find(arg) != std::string::npos;
        } else if (what == "lesson") { // where the diving lesson is: lesson BEAT | none
            is >> arg;
            ok = arg == (sophiaLesson() ? vf::game::lessonName(g.mind.lesson.beat) : "none");
            if (!ok)
                spdlog::info("game script: lesson {}, said {}, quiet {:.1f} s, under {:.1f} s, reads {:.1f}, voices {}, her turn {}, chat {}, line {}, she at {:.1f} {:.1f} {:.1f}",
                             vf::game::lessonName(g.mind.lesson.beat), g.mind.lesson.said, g.mind.lesson.quiet, g.mind.lesson.under, g.mind.lessonReads,
                             g.audio.mixer()->speaking(), g.herTurn(), g.chatting, bool(g.talkLine), g.mind.buddy.pos.x, g.mind.buddy.pos.y, g.mind.buddy.pos.z);
        } else if (what == "nosaid") { // nothing on the screen has it
            std::getline(is >> std::ws, arg);
            ok = std::none_of(g.messages.begin(), g.messages.end(),
                              [&](const GameMessage& m) { return m.text.find(arg) != std::string::npos; });
        } else if (what == "asked") { // his lines that were new in the last request
            size_t n = 0;
            is >> n;
            ok = g.talk.asked == n;
            if (!ok)
                spdlog::info("game script: asked with {} new lines", g.talk.asked);
        } else if (what == "told") { // in the words the last request described the moment with
            std::getline(is >> std::ws, arg);
            ok = !arg.empty() && g.talk.told.find(arg) != std::string::npos;
        } else if (what == "nochat") {
            std::getline(is >> std::ws, arg);
            ok = std::none_of(g.chatLog.begin(), g.chatLog.end(), [&](const auto& l) {
                return l.first == "Sophia" && l.second.find(arg) != std::string::npos;
            });
        } else if (what == "chat") {
            // a line she said this session: unlike `said` it outlives the
            // message TTL, so a late step can still assert it
            std::getline(is >> std::ws, arg);
            for (const auto& [who, line] : g.chatLog)
                ok = ok || (who == "Sophia" && line.find(arg) != std::string::npos);
        } else if (what == "regard") {
            // regard MEASURE LO HI: how he stands with her, in percent (sophia.chat.measures)
            float lo = 0.f, hi = 100.f;
            is >> arg >> lo >> hi;
            const float now = vf::game::regardLevel(g.data.sophiaChat.regard, g.state.regard, arg);
            ok = now >= lo && now <= hi;
            if (!ok)
                spdlog::info("game script: her {} is at {:.1f} %", arg, now);
        } else if (what == "remembers") {
            // remembers WORD | nothing [SECONDS]: what she has kept of their talks
            is >> arg;
            const auto& memory = g.state.sophiaMemory;
            std::replace(arg.begin(), arg.end(), '.', ' '); // (several words: kept.his.word)
            ok = arg == "nothing" ? memory.empty()
                                  : std::any_of(memory.begin(), memory.end(), [&](const vf::game::SophFact& f) {
                                        return f.text.find(arg) != std::string::npos;
                                    });
        } else if (what == "unread" || what == "nounread") {
            // unread|nounread TEXT: a line of the talk that waits to be thought over
            std::getline(is >> std::ws, arg);
            const auto& lines = g.state.sophiaUnread;
            ok = (what == "unread") == std::any_of(lines.begin(), lines.end(), [&](const auto& l) {
                     return l.second.find(arg) != std::string::npos;
                 });
        } else if (what == "feels") {
            // feels ID | nothing: what stands in her face and voice (sophia.feelings)
            is >> arg;
            float strength = 0.f;
            sophiaFeeling(strength);
            ok = arg == (strength > 0.f && !g.talk.feel.empty() ? g.talk.feel : "nothing");
            if (!ok)
                spdlog::info("game script: she feels '{}' ({:.2f})", g.talk.feel, strength);
        } else if (what == "face") { // face DEGREES: her face is turned to his, round and up
            float most = 10.f;
            is >> most;
            const glm::vec2 off = sophiaFaceOff();
            ok = std::max(std::abs(off.x), std::abs(off.y)) <= glm::radians(most);
            if (!ok)
                spdlog::info("game script: her face is {:.0f} and {:.0f} degrees off him (aside, up)",
                             glm::degrees(off.x), glm::degrees(off.y));
        } else if (what == "view") { // view DEGREES: her face is so near the middle of his view
            float most = 25.f;
            is >> most;
            const float off = glm::degrees(sophiaViewOff());
            ok = off <= most;
            if (!ok)
                spdlog::info("game script: her face is {:.0f} degrees off the middle of his view", off);
        } else if (what == "eyes") { // eyes open | shut: hers, as she lies in the sun
            is >> arg;
            ok = (arg == "shut") == (g.mind.sunShut > 0.8f) && (arg == "shut" || g.mind.sunShut < 0.2f);
            if (!ok)
                spdlog::info("game script: her eyes are {:.2f} shut", g.mind.sunShut);
        } else if (what == "talkline") {
            is >> arg;
            ok = arg == (g.talkLine ? "on" : "off");
        } else if (what == "hush") { // she is silent beside him at the fire, and likes it: on | off
            is >> arg;
            ok = arg == (g.mind.hush > 0.f ? "on" : "off");
        } else if (what == "quarrel") { // what stands between them: none | open | sorry
            is >> arg;
            const char* const stages[] = { "none", "open", "sorry" };
            const std::string now = stages[int(g.state.quarrel.stage)];
            ok = arg == now;
            if (!ok)
                spdlog::info("game script: the quarrel is {}", now);
        } else if (what == "order") { // what she is about: order ID | none
            is >> arg;
            ok = arg == g.mind.order;
            if (!ok)
                spdlog::info("game script: her order is '{}'", g.mind.order);
        } else if (what == "gesture") { // what her hands do: gesture ID | none
            is >> arg;
            ok = arg == (g.mind.gesture.empty() ? "none" : g.mind.gesture);
            if (!ok)
                spdlog::info("game script: her hands: '{}'", g.mind.gesture);
        } else if (what == "stance") { // how she stands: stance CLIP | any (settled in one of them) | none
            is >> arg;
            const SophiaMind::Stand& st = g.mind.stand;
            const std::string now = st.now && st.into >= 1.f && st.mix >= 1.f ? st.now->name : "none";
            ok = arg == now || (arg == "any" && now != "none");
        } else if (what == "her") {
            // her LEVEL LO HI (water, food, tiredness, warmth) | her STATE | her fine
            is >> arg;
            const vf::game::SophNeedInput in = sophiaNeeds();
            const std::map<std::string, float> levels { { "water", in.water }, { "food", in.fed },
                                                        { "tiredness", in.tired }, { "warmth", in.warmth } };
            if (const auto it = levels.find(arg); it != levels.end()) {
                float lo = 0.f, hi = 1.f;
                is >> lo >> hi;
                ok = it->second >= lo && it->second <= hi;
            } else {
                ok = vf::game::sophiaWorst(g.data.sophiaBody, in) == (arg == "fine" ? "" : arg);
            }
            if (!ok)
                spdlog::info("game script: her water {:.2f} food {:.2f} tiredness {:.2f} warmth {:.2f}",
                             in.water, in.fed, in.tired, in.warmth);
        } else if (what == "equipped") {
            is >> arg;
            ok = g.state.equipped == arg;
            if (!ok)
                spdlog::info("game script: '{}' in hand", g.state.equipped);
        } else if (what == "swing") { // "expect swing on | off": the tool strikes just now
            is >> arg;
            ok = (arg == "on" || arg == "off") && (g.swing < kWorkStroke) == (arg == "on");
        } else if (what == "hands") { // free (no tool in his); held | apart: his and hers
            is >> arg;
            ok = arg == "free" ? g.state.heldTool(g.data).empty() : g.mind.hands.held() == (arg == "held");
        } else if (what == "tool") {
            is >> arg;
            ok = g.state.heldTool(g.data) == arg;
        } else if (what == "logs") {
            int n = -1;
            is >> n;
            ok = g.state.rounds == n;
        } else if (what == "wood") {
            int n = -1;
            is >> n;
            ok = g.state.wood == n;
            if (!ok)
                spdlog::info("game script: {} logs", g.state.wood);
        } else if (what == "fire") {
            is >> arg;
            ok = g.state.fireBurns() == (arg == "on");
        } else if (what == "breath") { // "expect breath LOW HIGH": the air left, 0..1
            float lo = 0.f, hi = 1.f;
            is >> lo >> hi;
            ok = g.air >= lo - 1e-3f && g.air <= hi + 1e-3f;
            if (!ok)
                spdlog::info("game script: breath {:.3f}", g.air);
        } else if (what == "indoors" || what == "outdoors") { // as his ears have it
            ok = (g.ears.room.shelter > 0.5f) == (what == "indoors");
        } else if (what == "underwater") { // the head below the surface
            ok = g.player.inWater &&
                 g.player.pos.y + g.data.player.eye < g.data.player.waterLevel - 0.08f;
        } else if (what == "sign") { // "expect sign ok | up | look | none": her hand under water
            using vf::game::DiveSign;
            is >> arg;
            const DiveSign now = g.mind.signs.shows;
            ok = now == (arg == "ok" ? DiveSign::Ok : arg == "up" ? DiveSign::Up : arg == "look" ? DiveSign::Look : DiveSign::None);
        } else if (what == "dead") {
            ok = g.state.dead();
        } else if (what == "nodig") {
            ok = g.state.resources.empty();
        } else if (what == "sophia") {
            // "expect sophia sitting | standing | moved METRES": the character
            // layer's clip stance and how far she has wandered from her home,
            // logged in WORLD coordinates so a move is visible in the run log.
            is >> arg;
            ok = false;
            if (m_sophiaMicro >= 0 &&
                m_sophiaMicro < int(m_microBehaviours.size())) {
                const auto& b = m_microBehaviours[size_t(m_sophiaMicro)];
                const glm::vec3 home = b.homeOffset;
                const glm::vec3 d = b.offset - home;
                const float wandered = std::sqrt(d.x * d.x + d.z * d.z);
                if (arg == "sitting")
                    ok = b.clip && b.clipActive;
                else if (arg == "standing")
                    ok = !(b.clip && b.clipActive);
                else if (arg == "lying" || arg == "up") // in the bed, or not
                    ok = (sophiaLying() || sophiaSunning()) == (arg == "lying");
                else if (arg == "leaning") // on his shoulder,
                    ok = m_game.staging && m_game.armHold && m_game.shot.lean > 0.9f * vf::game::kArmLean;
                else if (arg == "cuddling") // on his towel, her head on his shoulder
                    ok = m_game.mind.cuddle.near >= 1.f;
                else if (arg == "kissing") // and up to his face from there
                    ok = m_game.mind.cuddle.kissShare() > 0.95f;
                else if (arg == "lap") // or with her head on his lap
                    ok = m_game.staging && m_game.lap > 0.95f;
                else if (arg == "faces") { // her body toward a world X Z point, within DEGREES
                    float x = 0.f, z = 0.f, within = 0.f;
                    is >> x >> z >> within;
                    const glm::vec3 her = b.toWorld(b.rig.center), to = b.renderRot() * b.rig.forward;
                    const float off = glm::degrees(std::abs(std::remainder(
                        std::atan2(x - her.x, z - her.z) - std::atan2(to.x, to.z), 6.28318531f)));
                    ok = bool(is) && off <= within;
                    spdlog::info("game script: sophia's body is {:.0f} degrees off, her head turned {:.0f}", off,
                                 glm::degrees(b.headTurnCur));
                } else if (arg == "near") { // within METRES of the player
                    float metres = 0.f;
                    is >> metres;
                    const glm::vec3 her = b.toWorld(b.rig.center);
                    const float apart = glm::distance(glm::vec2(her.x, her.z),
                                                      glm::vec2(feet.x, feet.z));
                    ok = bool(is) && apart <= metres;
                    spdlog::info("game script: sophia is {:.2f} m away", apart);
                } else if (arg == "at") { // within METRES of a world X Z point
                    float x = 0.f, z = 0.f, metres = 0.f;
                    is >> x >> z >> metres;
                    const glm::vec3 her = b.toWorld(b.rig.center);
                    const float apart = glm::distance(glm::vec2(her.x, her.z),
                                                      glm::vec2(x, z));
                    ok = bool(is) && apart <= metres;
                    spdlog::info("game script: sophia is {:.2f} m from ({:.2f},{:.2f})",
                                 apart, double(x), double(z));
                } else if (arg == "moved") {
                    float metres = 0.f;
                    is >> metres;
                    ok = bool(is) && wandered >= metres;
                }
                spdlog::info("game script: sophia {} clip \"{}\" at "
                             "{:.2f} {:.2f} {:.2f}, {:.2f} m from home",
                             ok ? "OK" : "not met",
                             b.clip ? b.clip->name : std::string("none"),
                             double(b.pivot.x + b.offset.x),
                             double(b.pivot.y + b.offset.y),
                             double(b.pivot.z + b.offset.z), double(wandered));
            }
        } else if (what == "solid" || what == "air" || what == "material") {
            glm::vec3 at(0.f);
            int mat = -1;
            is >> at.x >> at.y >> at.z;
            if (what == "material")
                is >> mat;
            const glm::ivec3 c = vf::game::cellOf(at);
            const vf::game::DigCell cell = gameCellQuery()(c.x, c.y, c.z);
            ok = bool(is) && (what == "air" ? !cell.solid
                              : cell.solid && (mat < 0 || cell.mat == mat));
            if (!ok)
                spdlog::info("game script: cell is {} material {}",
                             cell.solid ? "solid" : "air", cell.mat);
        } else if (what == "light" || what == "nolight") {
            glm::vec3 at(0.f);
            float r = 0.f;
            is >> at.x >> at.y >> at.z >> r;
            bool found = false;
            for (int i = 0; i < m_baseLights.count; ++i)
                found |= glm::distance(glm::vec3(m_baseLights.posRadius[i]), at) <= r;
            ok = bool(is) && found == (what == "light");
        } else if (what == "setting") {
            std::string name, value;
            is >> name >> value;
            const bool* flag = g.settings.option(name);
            ok = flag && *flag == (value == "on");
        } else if (what == "guidance") {
            is >> arg;
            ok = arg == vf::game::guidanceName(g.settings.guidance);
        } else if (what == "help") { // what the compass gives away now
            is >> arg;
            const vf::game::GoalHelp h =
                vf::game::goalHelp(g.settings.guidance, g.data.guide, g.goalWatch.seconds);
            ok = arg == (h.metres ? "metres" : h.mark ? "way" : "none");
        } else if (what == "renderer") {
            // both the stored choice and what the engine actually draws with
            is >> arg;
            const RenderMode drawn = arg == "voxels"   ? RenderMode::Svo
                                     : arg == "3dgs"   ? RenderMode::Dgs
                                     : arg == "hybrid" ? RenderMode::Hybrid
                                                       : RenderMode::Splats;
            ok = arg == vf::game::rendererName(g.settings.renderer) &&
                 m_renderMode == drawn;
        } else if (what == "bounce") { // indirect light of the current lamps
            is >> arg;
            ok = arg == "current" && m_bounceSerial == m_baseLightsSerial;
        } else if (what == "faces") { // voxel-face squares in the surfel bake
            is >> arg;
            ok = arg == "some" ? m_exactFaceSurfels > 0
                               : arg == "none" && m_exactFaceSurfels == 0;
        } else if (what == "resolution") {
            // both the stored choice and the size the engine draws at
            float want = 0.f;
            is >> want;
            const vf::game::RenderSize size = vf::game::renderSize(
                m_swapchain.extent().width, m_swapchain.extent().height, want);
            ok = bool(is) && std::abs(g.settings.resolutionScale - want) < 0.005f &&
                 m_offscreen.extent.width == size.width &&
                 m_offscreen.extent.height == size.height;
            if (!ok)
                spdlog::info("game script: drawing at {}x{}", m_offscreen.extent.width,
                             m_offscreen.extent.height);
        } else if (what == "grass") {
            // the switch and what is drawn: "off" must leave no cards behind
            is >> arg;
            const bool on = arg == "on";
            ok = (on || arg == "off") && g.settings.grass == on &&
                 m_furPass.hasGrass() == on;
        } else if (what == "timeofday") {
            // the choice, and the sun it gives ("story" = the story's clock)
            is >> arg;
            float want = -1.0f, elev = 0.f, azim = 0.f;
            ok = arg == "story" || parseSunTime(arg.c_str(), want);
            sunAnglesForTime(want >= 0.f ? want : g.state.clock, elev, azim);
            ok = ok && std::abs(g.settings.timeOfDay - want) < 0.01f &&
                 std::abs(m_sunDir.y - std::sin(glm::radians(elev))) < 0.01f;
        } else if (what == "splatsize") {
            float want = 0.f;
            is >> want;
            ok = bool(is) && std::abs(g.settings.splatSize - want) < 0.005f &&
                 std::abs(m_splatPass.radiusScale() - want) < 0.005f;
        } else if (what == "fur") {
            // the choice and what is drawn: "on" needs coats to draw
            is >> arg;
            const bool on = arg == "on";
            ok = (on || arg == "off") && g.settings.animalFur == on &&
                 m_furPass.coatsDrawn() == on;
        } else if (what == "voice" || what == "said" || what == "music" ||
                   what == "played" || what == "loop" || what == "noloop") {
            // what the mixer was asked to play (nothing needs a sound card)
            is >> arg;
            auto mix = g.audio.mixer();
            if (what == "voice") // speaking now or waiting its turn; "none"
                ok = arg == "none" ? mix->speaking().empty()
                                   : mix->queued("voice:" + arg);
            else if (what == "said")
                ok = mix->timesPlayed("voice:" + arg) > 0;
            else if (what == "music")
                ok = mix->musicName() == "music:" + arg;
            else if (what == "played")
                ok = mix->timesPlayed(arg) > 0;
            else {
                // an ambience by its own name, or a looping emitter by sound
                std::string key = arg;
                for (size_t i = 0; i < g.data.audio.emitters.size(); ++i)
                    if (g.data.audio.emitters[i].loop &&
                        g.data.audio.emitters[i].sound == arg)
                        key = "emitter" + std::to_string(i);
                ok = mix->looping(key) == (what == "loop");
            }
        } else if (what == "volume") {
            std::string name;
            float want = 0.f;
            is >> name >> want;
            const float* v = g.settings.volume(name);
            ok = bool(is) && v && std::abs(*v - want) < 0.005f;
        } else if (what == "screen") {
            is >> arg;
            ok = arg == screenName(g.screen);
        } else {
            failure = "unknown expectation";
        }
        done = ok;
        if (!ok && failure.empty()) {
            // An optional trailing SECONDS makes the check re-check each frame
            // until the window runs out (the `walk` pattern): use it whenever
            // the moment's timing depends on simulation state, not on a step.
            // Branches that read the rest of the line as text (`said`, `prompt`
            // and friends) take no timeout - the number would be their text.
            float etimeout = window;
            if (window <= 0.f)
                is >> etimeout;
            if (!(etimeout > 0.f) || s.elapsed > etimeout)
                failure = "expectation not met";
        }
    } else {
        failure = s.console ? "unknown command: 'help' lists them" : "unknown command";
    }

    if (!failure.empty()) {
        spdlog::error("game script: FAIL line {} '{}': {} (at {:.2f} {:.2f} {:.2f}, "
                      "prompt \"{}\", screen {})",
                      step.line, step.text, failure, feet.x, feet.y, feet.z, g.prompt,
                      screenName(g.screen));
        const bool goesOn = !s.console && std::getenv("VF_GAME_SCRIPT_GO_ON"); // all that is wrong in one run
        s.finished = !goesOn;
        if (s.console) {
            g.consoleSay("failed: " + step.text + " - " + failure);
            return {};
        }
        g.quit = !goesOn;
        g.exitStatus = 1;
        if (!goesOn)
            return {};
        done = true;
    }
    s.elapsed += dt;
    ++s.tick;
    if (done) {
        ++s.at;
        s.elapsed = 0.f;
        s.tick = 0;
        s.count = 0;
        s.stuckFor = 0.f;
    }
    return keys;
}

} // namespace app
} // namespace vf
