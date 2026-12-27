#pragma once
// The game's software mixer: effects heard "in the head", effects and loops
// placed in the world, music with cross-fades, and a queue of spoken lines.
// Pure (no device, no files), so it is tested by rendering into buffers.
#include "audio/clip.hpp"
#include "audio/room.hpp"
#include "audio/spatial.hpp"

#include <deque>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace vf::audio {

// A point in the world a sound comes from: full volume within `nearDist`,
// silent from `farDist` on.
struct Place {
    glm::vec3 pos { 0.f };
    float nearDist = 2.f;
    float farDist = 30.f;
    float wall = 0.f; // how much of it is behind walls, 0..1: dull and quieter
};

float distanceGain(float distance, float nearDist, float farDist);

class Mixer {
public:
    Mixer();

    // The recordings heard under a name; one is picked each time it plays.
    // Define before playing: replacing a name stops what plays it.
    void define(const std::string& name, std::vector<Clip> variants);
    bool has(const std::string& name) const { return m_bank.count(name) != 0; }

    void setListener(const Listener& l) { m_listener = l; }
    // Heard in the head; `inRoom`: made where he is, so the room answers it.
    void play(const std::string& name, float gain = 1.f, bool inRoom = true);
    void playAt(const std::string& name, const Place& place, float gain = 1.f);
    // Start or update the looping sound `key`; without a place it is ambience.
    void loop(const std::string& key, const std::string& name, float gain,
              const Place* place = nullptr);
    void stopLoop(const std::string& key);
    // Cross-fade to this piece ("" fades to silence); it repeats.
    void music(const std::string& name);
    // Queue a spoken line; hush() drops the current one and the queue. A line
    // is heard in the head (his own words), or, `fromSpeaker`, from where the
    // speaker is (placeSpeaker; in the head while there is none).
    void say(const std::string& name, bool fromSpeaker = false);
    void placeSpeaker(const Place* place);
    // Is the line being spoken the speaker's?
    bool speakerTalks() const { return !m_speech.empty() && m_speech.front().fromSpeaker; }
    void hush();
    // Only she falls silent: her line fades out within `fadeSeconds`, what she
    // still had to say goes; his own lines stay.
    void hushSpeaker(float fadeSeconds);
    // A film's sound, heard alone: everything else fades out and stands still
    // until the film is taken away (null). An empty clip is a silent film.
    void film(std::shared_ptr<const Clip> sound);
    // Seconds of the film that have been heard, its clock; -1 without one.
    double filmAt() const;
    void setSpeechPaused(bool paused) { m_speechPaused = paused; }

    // The room the listener is in (it changes over a moment, not at once).
    void setRoom(const Room& room) { m_roomWanted = room; }

    // 0..1 each. `world` further turns down effects (the pause menu).
    void setVolumes(float music, float effects, float voice);
    void setMaster(float v) { m_master = v; }
    void setWorldLevel(float v) { m_worldLevel = v; }

    // How placed sounds are rendered; `binaural` may be null.
    void setBinaural(std::unique_ptr<Spatializer> binaural);
    void setSpatial(bool binauralWanted) { m_wantBinaural = binauralWanted; }
    const char* spatializerName() const { return spatializer().name(); }

    // Interleaved stereo; overwrites `out`.
    void render(float* out, size_t frames);

    // What is going on (for the game's tests).
    const std::string& musicName() const { return m_musicName; }
    std::string speaking() const;          // the current line, "" if silent
    // How loud that line is right now, 0..1 of its own loud passages; -1 when
    // nothing is being spoken. Drives a speaking mouth.
    float speakingLevel() const;
    // How far that line has got, 0..1; -1 when nothing is being spoken.
    float speakingShare() const;
    bool queued(const std::string& name) const; // current or waiting
    size_t soundCount() const { return m_shots.size() + m_loops.size(); }
    unsigned timesPlayed(const std::string& name) const;
    bool looping(const std::string& key) const { return m_loops.count(key) != 0; }

private:
    // A wall in between takes the treble and some of the level.
    struct Muffle {
        float wall = -1.f; // of the last block (ramped), < 0 = new
        float low = 0.f;
        float want = 0.f, from = 0.f;
        void begin(float wanted);
        float operator()(float v, int i);
    };
    struct Sound {
        const Clip* clip = nullptr;
        std::string name;
        size_t at = 0;
        float gain = 1.f;
        bool loop = false;
        bool placed = false;
        Place place;
        int slot = -1;       // spatialiser slot while audible
        float level = -1.f;  // gain of the last block (ramped), < 0 = new
        bool inRoom = false; // sounds in the room he is in
        Muffle muffle;
    };
    struct Deck {
        std::string name;
        const Clip* clip = nullptr;
        size_t at = 0;
        float level = 0.f;
    };
    struct Line {
        std::string name;
        const Clip* clip = nullptr;
        bool fromSpeaker = false;
        size_t fade = 0, fadeLeft = 0; // frames, while it is fading out
    };

    const Clip* pick(const std::string& name);
    Spatializer& spatializer() const
    {
        return m_wantBinaural && m_binaural ? *m_binaural : *m_pan;
    }
    void renderBlock(float* left, float* right);

    std::map<std::string, std::vector<Clip>> m_bank;
    std::map<std::string, unsigned> m_played;
    std::vector<Sound> m_shots;
    std::map<std::string, Sound> m_loops;
    std::vector<Deck> m_decks;
    std::string m_musicName;
    std::deque<Line> m_speech;
    size_t m_speechAt = 0;
    size_t m_speechGap = 0;
    bool m_speechPaused = false;
    bool m_hasSpeaker = false;
    Place m_speaker;
    float m_speakerLevel = -1.f; // distance gain of the last block (ramped), < 0 = new
    Muffle m_speakerMuffle;
    Room m_room, m_roomWanted;
    RoomEcho m_echo;
    std::vector<float> m_echoIn; // what the room hears of this block
    float m_musicVol = 1.f, m_effectsVol = 1.f, m_voiceVol = 1.f;
    float m_master = 1.f, m_worldLevel = 1.f;
    float m_duck = 1.f; // music and effects step back while someone speaks
    Listener m_listener;
    std::unique_ptr<Spatializer> m_pan, m_binaural;
    bool m_wantBinaural = true;
    int m_tail = 0;     // blocks the spatialiser still rings
    std::mt19937 m_rng { 7u };
    std::vector<float> m_slotBuf;                 // kSpatialSlots * kBlock
    std::vector<float> m_left, m_right;           // the current block
    size_t m_blockAt = kBlock;                    // frames of it already out
    std::shared_ptr<const Clip> m_film;
    size_t m_filmFrame = 0;
    float m_beside = 1.f; // how much of everything else is heard beside a film
};

} // namespace vf::audio
