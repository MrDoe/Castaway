// What the game sounds like: loading the scenery's recordings, and each frame
// telling the mixer where the ears are, which music fits, what speaks and which
// animals and machines are calling. The files and places are game.json data.
#include "app/app.hpp"

#include "audio/synth.hpp"
#include "game/shore.hpp"
#include "voxel/heightmap.hpp"
#include "voxel/worldfile.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace vf {
namespace app {

namespace {

constexpr const char* kMusic = "music:";
constexpr const char* kVoice = "voice:";
// Her voice: full this near, out of earshot this far (metres).
constexpr float kHerVoiceNear = 2.f, kHerVoiceFar = 32.f;

} // namespace

bool App::gameLoadAudio()
{
    GameRuntime& g = m_game;
    const vf::game::AudioDef& a = g.data.audio;
    size_t loaded = 0, failed = 0;
    // a file that cannot be read is reported and left out: the synthesised
    // sound of that name (if any) stays, and the game goes on
    const auto load = [&](const std::string& name, const std::vector<std::string>& files,
                          int channels) {
        std::vector<vf::audio::Clip> variants;
        for (const std::string& file : files) {
            vf::audio::Clip c;
            std::string err;
            if (vf::audio::decodeClip(g.root + "/" + file, channels, c, err)) {
                variants.push_back(std::move(c));
                ++loaded;
            } else {
                spdlog::warn("game audio: {}", err);
                ++failed;
            }
        }
        if (!variants.empty())
            g.audio.mixer()->define(name, std::move(variants));
    };
    for (const auto& [name, files] : a.sounds)
        load(name, files, 1);
    for (const auto& [role, file] : a.music)
        load(kMusic + role, { file }, 2);
    for (const auto& [id, file] : a.voices)
        load(kVoice + id, { file }, 1);

    // emitters on a micro layer follow that layer's object
    std::vector<vf::voxel::worldfile::WorldLayer> layers;
    vf::voxel::worldfile::loadManifest(g.root + "/world.json", layers);
    g.emitters.assign(a.emitters.size(), {});
    for (size_t i = 0; i < a.emitters.size(); ++i) {
        const vf::game::EmitterDef& e = a.emitters[i];
        GameEmitter& live = g.emitters[i];
        live.timer = e.everyMax * float(g.rng() % 1000u) / 1000.0f;
        if (e.layer.empty())
            continue;
        const auto it = std::find_if(layers.begin(), layers.end(),
                                     [&](const auto& l) { return l.name == e.layer; });
        if (it == layers.end()) {
            spdlog::critical("game audio: emitter on unknown layer '{}'", e.layer);
            return false;
        }
        live.layerFile = it->file;
    }
    // interactables on a micro layer follow that layer's object
    g.interactLayerFile.assign(g.data.interactables.size(), {});
    for (size_t i = 0; i < g.data.interactables.size(); ++i) {
        const vf::game::InteractDef& it = g.data.interactables[i];
        if (it.layer.empty())
            continue;
        const auto fit = std::find_if(layers.begin(), layers.end(),
                                      [&](const auto& l) { return l.name == it.layer; });
        if (fit == layers.end()) {
            spdlog::critical("game: interactable '{}' on unknown layer '{}'", it.id, it.layer);
            return false;
        }
        g.interactLayerFile[i] = fit->file;
    }
    if (!a.sounds.empty() || !a.voices.empty()) {
        spdlog::info("game audio: {} files loaded, {} failed, {} emitters", loaded, failed,
                     a.emitters.size());
        g.audio.initSpatial();
    }
    gameChatPreloadTts(); // eager-load the selected TTS model in the background
    return true;
}

std::pair<std::string, std::string> App::gameSubtitle()
{
    GameRuntime& g = m_game;
    const std::string now = g.audio.mixer()->speaking();
    if (!now.starts_with(kVoice))
        return {};
    const std::string id = now.substr(std::string(kVoice).size());
    // (what was made for her this minute has no line of its own)
    if (!g.talk.sounding.empty() && id == g.talk.sounding)
        return { "Sophia", g.talk.soundingText };
    const auto it = g.data.audio.lines.find(id);
    if (it == g.data.audio.lines.end())
        return {};
    if (it->second.speaker == "player")
        return { "", it->second.words };
    return { g.data.sophiaSpeaks(id) ? "Sophia" : "The tape", it->second.words };
}

void App::gameSpeak(const std::string& line)
{
    GameRuntime& g = m_game;
    if (line.empty() || g.audio.mixer()->queued(kVoice + line)) // (nobody says a thing twice in a row)
        return;
    g.audio.mixer()->say(kVoice + line, g.data.sophiaSpeaks(line));
    if (const auto it = g.data.audio.lines.find(line); it != g.data.audio.lines.end())
        g.said.push_back({ it->second.words, 7.f }); // (as long as a written one)
}

// Her mouth as she holds her head now: standing, seated or lying.
bool App::sophiaMouth(glm::vec3& out) const
{
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size() ||
        size_t(m_sophiaMicro) >= m_microOccluders.size())
        return false;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    if (!b.active)
        return false;
    const auto bone = std::find_if(b.rig.bones.begin(), b.rig.bones.end(),
                                   [](const auto& q) { return q.name == "head"; });
    const size_t head = size_t(bone - b.rig.bones.begin());
    const auto eyes = m_glbEyes.find(m_sophiaMicro);
    if (head < b.boneRot.size() && head < b.boneXform.size() && eyes != m_glbEyes.end()) {
        constexpr float kBelowEyes = 0.07f;
        out = b.toWorld(b.boneRot[head] * (eyes->second - kBelowEyes * b.rig.up) + b.boneXform[head]);
        return true;
    }
    // (a model without them: near the top of its box)
    const vf::voxel::MicroOccluder& o = m_microOccluders[size_t(m_sophiaMicro)];
    out = glm::vec3(0.5f * (o.aabbMin.x + o.aabbMax.x), glm::mix(o.aabbMin.y, o.aabbMax.y, 0.88f),
                    0.5f * (o.aabbMin.z + o.aabbMax.z)) +
          b.renderOffset();
    return true;
}

void App::gameSay(const std::string& event, float cooldown)
{
    GameRuntime& g = m_game;
    const auto it = g.data.audio.say.find(event);
    if (it == g.data.audio.say.end())
        return;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto last = g.saidAt.find(event);
    if (last != g.saidAt.end() && now - last->second < double(cooldown))
        return;
    const std::vector<std::string>& lines = it->second;
    size_t& next = g.saidNext[event];
    const std::string& id = lines[next % lines.size()];
    if (g.audio.mixer()->queued(kVoice + id))
        return;
    ++next;
    g.saidAt[event] = now;
    gameSpeak(id);
}

// Where an emitter is heard from now; false while its object is not there.
bool App::gameEmitterPlace(size_t i, vf::audio::Place& out)
{
    const vf::game::EmitterDef& e = m_game.data.audio.emitters[i];
    out = { e.pos, e.nearDist, e.farDist };
    const std::string& file = m_game.emitters[i].layerFile;
    if (e.layer.empty())
        return true;
    for (size_t k = 0; k < m_microOccluders.size(); ++k) {
        const vf::voxel::MicroOccluder& o = m_microOccluders[k];
        if (o.layerFile != file)
            continue;
        out.pos = 0.5f * (o.aabbMin + o.aabbMax);
        if (k < m_microBehaviours.size() && m_microBehaviours[k].active)
            out.pos += m_microBehaviours[k].renderOffset();
        return true;
    }
    return false;
}

void App::gameUpdateAudio(float dt)
{
    GameRuntime& g = m_game;
    const bool fromTitle = g.screen == GameScreen::Options &&
                           g.optionsBack == GameScreen::Title;
    const bool title = g.screen == GameScreen::Title || g.screen == GameScreen::Intro || g.screen == GameScreen::Film ||
                       g.screen == GameScreen::Slots ||
                       (g.screen == GameScreen::ConfirmNew &&
                        g.confirmBack == GameScreen::Title) ||
                       fromTitle;
    const bool playing = g.screen == GameScreen::Playing;

    // the intro is read when its panel opens; leaving for the menu ends talk
    if (g.screen != g.heardScreen) {
        if (g.screen == GameScreen::Intro) {
            g.audio.mixer()->hush();
            if (gameHasFilm())
                gameFilmPrepare(); // it tells the story
            else
                gameSpeak(g.data.audio.intro);
        } else if (g.screen == GameScreen::Title) {
            g.audio.mixer()->hush();
        }
        g.heardScreen = g.screen;
    }

    // places first: they need no lock
    const vf::game::AudioDef& a = g.data.audio;
    std::vector<vf::audio::Place> places(a.emitters.size());
    std::vector<bool> present(a.emitters.size(), false);
    for (size_t i = 0; i < a.emitters.size(); ++i)
        present[i] = (a.emitters[i].when.empty() || g.state.has(a.emitters[i].when)) &&
                     g.worldReady && gameEmitterPlace(i, places[i]);

    vf::audio::Place her { {}, kHerVoiceNear, kHerVoiceFar };
    if (!g.mind.calling.empty() && g.talk.soundingText == g.mind.calling) { // she is calling
        her.nearDist = g.data.sophiaCall.voiceNear;
        her.farDist = g.data.sophiaCall.voiceFar;
    }
    const bool sheIsThere = !title && g.worldReady && sophiaMouth(her.pos);

    if (title || !g.worldReady)
        g.ears = {};
    else
        gameHearRoom(sheIsThere ? &her : nullptr, places, present);
    her.wall = g.ears.herWall;
    // under water all that sounds above it is heard as through a wall
    const bool under = !title && g.worldReady && g.player.inWater && m_camera.pos.y < g.data.player.waterLevel - 0.08f;
    if (under) {
        her.wall = 1.f;
        for (vf::audio::Place& p : places)
            p.wall = 1.f;
    }

    // the sea, from the nearest shore; walking along between two it moves over
    const vf::game::ShoreDef& sea = a.shore;
    const glm::vec2 here(m_camera.pos.x, m_camera.pos.z);
    if (!title && g.worldReady && !sea.sound.empty() && glm::distance(here, g.ears.shoreFrom) > 0.5f) {
        const bool anew = !g.ears.shoreFound || glm::distance(here, g.ears.shoreFrom) > 5.f;
        glm::vec2 found;
        g.ears.shoreFound = vf::game::nearestShore(
            here, [](float x, float z) { return vf::voxel::sharedHeightmap().sample(x, z); },
            g.data.player.waterLevel, sea.farDist, found);
        g.ears.shoreFrom = here;
        g.ears.shoreAim = found;
        if (anew)
            g.ears.shore = found;
    }
    g.ears.shore += (g.ears.shoreAim - g.ears.shore) * std::min(1.f, dt * 1.5f);
    const vf::audio::Place shore { glm::vec3(g.ears.shore.x, g.data.player.waterLevel, g.ears.shore.y),
                                   sea.nearDist, sea.farDist, 1.f - g.ears.outdoors };

    {
        auto mix = g.audio.mixer();
        mix->setRoom(g.ears.room);
        mix->placeSpeaker(sheIsThere ? &her : nullptr);
        mix->setListener({ m_camera.pos, m_camera.yaw, m_camera.pitch });
        mix->setVolumes(g.settings.musicVolume, g.settings.effectsVolume,
                        g.settings.voiceVolume);
        mix->setSpatial(g.settings.spatialAudio);
        mix->setWorldLevel(playing || g.screen == GameScreen::Win ? 1.0f : 0.4f);
        mix->setSpeechPaused(g.screen == GameScreen::Paused ||
                             (g.screen == GameScreen::Options && !fromTitle));
        std::string piece = title ? "title" : g.state.won() ? "win" : "explore";
        // the player's own choice, if the scenery has that piece
        if (mix->has(kMusic + g.settings.musicTrack))
            piece = g.settings.musicTrack;
        mix->music(mix->has(kMusic + piece) ? kMusic + piece : std::string());

        if (under && mix->has("underwater"))
            mix->loop("underwater", "underwater", 0.8f);
        else
            mix->stopLoop("underwater");
        if (title && !sea.sound.empty())
            mix->loop("shore", sea.sound, 0.3f * sea.gain); // from nowhere, under the title's music
        else if (g.ears.shoreFound)
            mix->loop("shore", sea.sound, under ? 0.f : sea.gain * g.ears.outdoors, &shore);
        else
            mix->stopLoop("shore");
        if (const vf::game::WindDef& w = a.wind; !title && g.worldReady && !w.sound.empty()) {
            g.ears.windTime += dt;
            const float t = g.ears.windTime; // (three waves that never meet again the same way)
            const float gust = 0.62f + 0.18f * std::sin(0.31f * t) + 0.12f * std::sin(0.127f * t + 1.f) +
                               0.08f * std::sin(0.83f * t);
            const float up = std::clamp((m_camera.pos.y - g.data.player.waterLevel) / w.high, 0.f, 1.f);
            mix->loop("wind", w.sound, under ? 0.f : glm::mix(w.gain, w.highGain, up) * gust * g.ears.outdoors);
        } else {
            mix->stopLoop("wind");
        }

        for (size_t i = 0; i < a.emitters.size(); ++i) {
            const vf::game::EmitterDef& e = a.emitters[i];
            const std::string key = "emitter" + std::to_string(i);
            if (e.loop) {
                if (present[i])
                    mix->loop(key, e.sound, e.gain, &places[i]);
                else
                    mix->stopLoop(key);
                continue;
            }
            if (!present[i] || !playing)
                continue;
            float& timer = g.emitters[i].timer;
            timer -= dt;
            if (timer > 0.0f)
                continue;
            timer = e.everyMin +
                    (e.everyMax - e.everyMin) * float(g.rng() % 1000u) / 1000.0f;
            mix->playAt(e.sound, places[i], e.gain);
        }
    }
    g.audio.update(dt);
}

} // namespace app
} // namespace vf
