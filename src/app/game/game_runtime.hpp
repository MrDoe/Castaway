#pragma once
// The live state of game mode, held by App as `m_game`. The rules live in
// src/game/ (pure, unit-tested); the files in src/app/game/ connect them to
// the engine:
//   game_mode.cpp    start-up, the per-frame update, interaction and effects
//   game_hud.cpp     what is drawn over the view, and the menus
//   game_script.cpp  a scripted, deterministic playthrough (VF_GAME_SCRIPT)
//   game_audio.cpp   music, speech and the sounds around the player
//   game_film.cpp    the film that opens a new game
#include "ai/ollama_client.hpp"
#include "audio/audio_engine.hpp"
#include "game/memory.hpp"
#include "game/water_rings.hpp"
#include "game/dive_along.hpp"
#include "game/dive_course.hpp"
#include "game/dive_signs.hpp"
#include "game/attention.hpp"
#include "game/cuddle.hpp"
#include "game/game_keys.hpp"
#include "game/game_state.hpp"
#include "game/gamepad.hpp"
#include "game/hand_in_hand.hpp"
#include "game/present_watch.hpp"
#include "game/sense.hpp"
#include "game/settings.hpp"
#include "game/sophia_intent.hpp"
#include "game/timing.hpp"
#include "voxel/prop_track.hpp"
#include "voxel/micro_clip.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <glm/glm.hpp>

#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <thread>
#include <string>
#include <vector>

namespace vf {
namespace app {

inline constexpr float kHerNeed = 0.25f;         // of water, food or warmth: below it she calls for him
inline constexpr float kNeedCallSeconds = 12.f; // and does not wait longer than this
inline constexpr float kPushSeconds = 0.6f; // her push, and his step back

enum class GameScreen { Title, Intro, Film, Playing, Paused, ConfirmNew, Options, Win, Note, GameOver, Rest, Inventory, Missions, Slots, Choice };

struct GameFilm; // game_film.cpp
struct GameFilmDelete {
    void operator()(GameFilm* film) const;
};

using vf::game::GameKeys;

// Her bag and its strap, bone by bone, and what she is doing with it.
struct SophiaBag {
    enum class Lies { Ground, Hands, Worn };
    vf::voxel::PropTrack track;
    bool tried = false;          // the track has been looked for
    int world = -1;              // the bag among the micro objects
    float clip = -1.f;           // seconds into her motion with it; < 0: not at it
    int way = 1;                 // 1: takes it up, -1: puts it down
    bool found = false;          // it is the finding, with all she says
    size_t said = 0;             // of its lines
    bool down = false;           // she has put it somewhere, and will fetch it
    glm::vec3 at { 0.f };        // it lies before someone standing here,
    float yaw = 0.f;             // facing this way
    // the search
    size_t look = 0;             // which place she is at,
    float lookFor = -1.f;        // and for how long
    bool near = false;           // she has seen it lying there
    float wait = 0.f;            // for him to come and see
    float unreached = 0.f;       // seconds she has tried to get back to it
    // what shows
    Lies lies = Lies::Ground;
    std::vector<vf::voxel::PropPose> shown, from;
    float fade = 0.f;            // seconds left of its way from `from`
};

// Sophia's standing order and the mailbox of her own thoughts.
// What she has seen of him so far (sophia_notice.cpp).
struct SophiaNotice {
    bool known = false;          // the rest is that of this game (not just after loading one)
    std::set<std::string> story; // the flags of sophia.story that hold
    std::string inHand;
    float heldFor = 0.f;
    bool fire = false;
    int rings = 0, wood = 0;
    std::map<std::string, float> remarked; // reaction id -> when she last made it
    vf::game::GazeWatch gaze;
};

// Where vectors for texts come from, and the game's own llama.cpp for them (sophia_sense.cpp).
struct EmbedSource {
    std::string url, key, model;
    bool mayStart = false; // a server of its own, where nobody answers
};
struct EmbedServer {
    std::mutex mtx; // one asks at a time; all below but `over`
    int pid = -1;
    bool up = false, failed = false;
    std::atomic<bool> over { false }; // the game is ending
};

struct SophiaMind {
    SophiaNotice notice;
    // (Asking: she comes for the tool he has; Fetching: at the pile and on her way there)
    enum class Phase { Idle, Asking, Fetching, Going, Working, Returning };
    enum class ThinkMode { None, Initiative, React };
    std::string order = "none"; // come, follow, stay or a job id
    // ...
    ThinkMode thinkMode = ThinkMode::None;
    std::string reactId;        // reaction in flight (empty = none)
    Phase phase = Phase::Idle;
    bool working = false;       // the job's clip is running
    float fist = 0.f;           // how far her hand is closed round what she holds (0..1)
    std::string fistWant;       // the clip that closes it now (empty = it opens)
    std::string fistClip;       // the one it is closed by
    float loose = 0.f;          // how far her empty hands hang loose, the fingers a little bent
    std::string fistLeft;       // the one that closes her left hand, as far as both are on the axe
    float cob = -1.f;           // s since her hand went out for the cob he gives her; < 0 none
    float cobPause = 0.f;       // s it rests before the next bite, while she speaks
    float t = 0.f;              // time at work
    // Her work at the chopping block (sophia_chop.cpp): the tool there is only
    // one of (an item id), whether it was his, the logs still to split and those
    // split, the clock of her strokes (< 0: a pause), and him in her way.
    std::string holds;
    bool holdsHis = false;
    int logsLeft = 0, split = 0;
    float armLoad = 0.f;        // how far her arm is bent round the logs she carries
    bool axeReady = false;      // she stands at the block, the axe before her in both hands
    float axeBoth = 0.f;        // how far both are on it, and where it is then: the end of
    glm::vec3 axeEnd { 0.f };   // its haft and its turn, in her own frame
    glm::mat3 axeTurn { 1.f };
    // Her hands and her nearness in a talk (sophia_hands.cpp).
    std::string saying;         // her last sentence of a talk
    std::string gesture;        // what her hands do now (empty: nothing)
    std::string gestureOnly;    // the test console repeats this one (empty: it does not)
    float gestureClock = 0.f;
    std::vector<float> hisPauses; // s he took to answer her, the last few
    float awayFor = 0.f, backFor = 0.f; // s he has been far away; s left of his being back
    bool wasAway = false;       // for so long that she is glad of it
    glm::vec3 touchFrom { 0.f }; // where he stood as she touched him,
    float touchAgo = -1.f;      // and how long ago (< 0: it is over)
    bool talkOpen = false;
    bool heSpoke = false;       // the same of his own words in it
    float leansIn = 0.f;        // s until she may lean on him again
    bool leanNext = false;      // she has just said or done something that goes with it
    float together = 0.f;       // s they have sat side by side in silence
    bool along = false;         // she comes along while they talk (no order of his)
    vf::game::HandInHand hands; // his hand in hers as they walk (sophia_handhold.cpp):
    glm::vec2 handDir { 0.f, 1.f }; // the way they go, the side of him she is at
    glm::vec3 handGive { 0.f };     // how far his arm falls short: the hands meet that much nearer
    float handSide = -1.f;          // (-1 his left, 1 his right), and at which there
    bool handLed = false;           // she walks at his side without an order
    float handLook = 0.f;           // is room for her, left and right (looked at again in so many s)
    bool handRoomAt[2] = { false, false };
    float nearer = 0.f;         // m from him that she is stepping to (0: she is not)
    float nearerDue = 0.f;      // s left in which she may still set out
    float nearerFor = 0.f;
    glm::vec2 nearerHim { 0.f }; // where he stood as she set out
    float beat = 0.f;
    bool warned = false;
    float warnedAt = -1e9f;
    size_t warnSaid = 0;
    float stuck = 0.f;          // seconds without getting anywhere
    glm::vec2 last { 0.f };
    std::vector<glm::vec2> path; // way points to the goal (walk_path), and the
    std::vector<float> pathY;    // ground under each
    size_t step = 0;
    glm::vec2 stepFrom { 0.f };  // start of the followed segment (step 0)
    glm::vec2 pathGoal { 1e9f };
    bool pathReached = false;    // adopted route actually reaches the goal
    float pathMetric = 1e9f;     // height-aware distance of the route's end
    float searchWait = 0.f;      // until the route may be searched again
    float noWay = 0.f;           // the wait after a search that found none
    float checkIn = 0.f;         // until the way ahead is looked at again
    float pathFromY = -1e9f;     // her feet height when the way was searched
    // Navigation ownership: sophiaWalkTo sets this while it steers; the
    // generic animal obstacle response then only withdraws a refused step
    // (never chooses a heading) and reports it so the follower can respond.
    bool navDriving = false;
    bool navWantWalk = false;
    bool navOnRoute = false;     // on a searched way: no second collision test
    bool pathBlocked = false;
    float navStepUp = 0.45f;     // step-up band of the adopted route's rules
    float doorCooldown = 0.f;    // until she asks him through a door again
    int doorIndex = -1;          // the shut door her way ends at, to be opened there
    float doorFor = 0.f;         // seconds she has stood at it
    glm::vec3 byHim { 1e9f };    // the place beside him she makes for,
    glm::vec3 byHimFor { 1e9f }; // chosen when he stood here
    glm::vec2 awayGoal { 1e9f };   // where she walks off to when he was unkind
    float stepAccum = 0.f;       // metres walked since her last audible step
    float best = 1e9f, lost = 0.f; // nearest yet to the goal; time without gain
    float baseSpeed = -1.f;     // her own walking speed
    float attention = 0.f;      // seconds she still turns to him
    bool bySide = false;        // the two sit together by the fire
    bool turning = false;       // her body is coming round, not only her head
    float away = 0.f;           // how long he has been out of earshot
    float wave = 0.f;           // seconds of a raised hand left
    float breath = 0.f, look = 0.f; // standing about: breathing clock, head turn
    struct Stand {              // ... and in which way (sophia_stand.cpp)
        const vf::voxel::MicroClip* now = nullptr;
        const vf::voxel::MicroClip* was = nullptr; // the one before, until `mix` is 1
        float t = 0.f, mix = 1.f;
        float into = 0.f;       // how far she is in it since her last step (0..1)
        float left = 0.f;       // s until she shifts to another
        float waits = 0.f;      // s she has stood there for him
        bool impatient = false; // for so long that it shows
        std::string only;       // the test console keeps her in this one (empty: it does not)
    } stand;
    float callIn = 20.f;        // s until she next calls him from afar
    std::string calling;        // what she calls, for as long as it is the last she said
    float talkIn = 25.f;        // until she next thinks of saying something
    uint32_t seed = 40692;
    bool testGiven = false;
    bool toldHowToAnswer = false;
    bool toldToRead = false; // that her words can be read, once, when her voice is away
    bool talked = false;        // had the first talk, as last seen
    std::vector<std::string> said; // her last lines, so she does not repeat them
    std::string pendingSay, pendingWav, pendingFeel; // said once she has walked up
    float pendingAge = 0.f;
    std::thread thread;
    std::atomic<bool> quit { false };
    std::mutex mtx;             // guards the mailbox below
    bool busy = false, ready = false;
    std::string say, action, wav, feel;
    uint64_t gen = 0;           // bumped when the game changes under her (mtx)
    // What just happened, for her awareness in the chat/steering state.
    std::string lastEvent;
    float lastEventAge = 1e9f;
    // Her needs (the levels are GameState::her; sophia_body.cpp): seconds until
    // she may look after herself again, what she goes back to then, and the
    // motion that shows how she is.
    float careIn = 0.f;
    float tellIn = 0.f; // s until she next says what she cannot help herself
    std::map<std::string, float> careAgain; // s until the same need may move her once more
    std::string careThen;
    std::set<std::string> toldWithout; // what she has told him about, until it is over
    float askedAgo = 1e9f;      // s since she asked him for the bottle, how often she has,
    size_t askedCount = 0;
    bool asksBottle = false;    // and that she is on her way to him to ask
    float showIn = 12.f, showFor = 0.f;
    const void* showClip = nullptr;
    float showEyes = 0.f; // where her eyes are meanwhile (SophStateDef::eyes)
    size_t chatSeen = 0;        // lines of chatLog already in GameState::sophiaUnread
    size_t reading = 0;         // of those, how many the model is making facts of
    float memoryIn = 0.f;       // s until it may be asked for that (again)
    std::vector<std::pair<std::string, std::string>> loadedUnread; // sophiaUnread of the loaded save, taken in sophiaMindReset
    // Embeddings for relevant-memories retrieval (sophia_mind.cpp, under
    // mtx): fact key (kind|text) -> vector, and the latest of his lines.
    std::map<std::string, std::vector<float>> factEmbeddings;
    std::vector<float> topicEmbedding;
    std::string topicText; // what topicEmbedding is the embedding of
    std::vector<std::vector<float>> senseVecs; // of vf::game::senseExamples, once they are there
    vf::game::SaidBefore saidBefore;           // her last sentences by their meaning (mtx)
    std::thread embedThread;
    bool embedBusy = false;
    float embedIn = 0.f;   // s until it is asked again, after no answer (mtx)
    uint64_t embedGen = 0; // bumped when the game or the embedding model changes (mtx)
    // Thinking a talk over goes on beside everything else (all but the thread: mtx).
    std::thread memoryThread;
    vf::game::TalkCalm calm;    // memory is written only when the talk has come to rest
    bool memoryBusy = false, memoryReady = false, memoryOk = false;
    std::string memoryText;
    uint64_t memoryGen = 0;     // bumped with another game
    std::string bringsUp;       // the fact her own thought in flight is about
    float recallIn = 0.f;       // s until she comes back to something from earlier again
    std::string placeBoth;      // the place the two of them are at (an action's id)
    std::string gives;          // what he has just given her, for the moment that makes
    bool restored = false;      // saved order already resumed this game
    // Agency (sophia-agency-roadmap): what she witnessed, what she takes up
    // herself, and the moments she notices the first time they change.
    std::vector<vf::game::SophEpisode> episodes; // witnessed moments, oldest first
    float idle = 0.f;           // seconds with no order and nothing on her mind
    float selfOrderIn = 0.f;    // cooldown before she may choose work again
    glm::vec2 lookAt { 1e9f };  // world xz of a witnessed moment (head turn)
    float lookAtFresh = 0.f;    // seconds left of that turn
    bool sawFireBurns = false;  // the edge detectors live in sophiaMindTick
    bool sawNight = false;
    bool sawWet = false;
    bool comeArrived = false;   // the come order: she has reached him and spoke
    // Showing him round (game.json sophia.tours): which one, where in it, how
    // long there, and until she may think of one again.
    int tour = -1;
    size_t tourStop = 0;
    float tourFor = -1.f, tourWait = 0.f, tourIn = 0.f;
    glm::vec2 tourAt { 1e9f };   // where she last got on, on the way to a stop
    bool tourSaid = false;
    std::string tourThen;       // the order she goes back to after it
    std::map<std::string, float> again; // seconds until she takes this up herself again
    std::string refused;        // what she last said no to and may be talked into,
    std::string consent;        // the kiss or hug he has just asked her for
    float consentAt = -1e9f;    // (GameRuntime::time)
    float refusedAt = -1e9f;    // when (GameRuntime::time),
    std::string givesIn;        // and once he goes on asking: she no longer minds this
    // Her own will (sophia_will.cpp): what he asked for (`first`) while she sees to
    // herself, the action that does and the want it is for.
    std::string first, firstDoing, firstNeed;
    size_t linesSaid = 0;       // the lines for it take turns
    float quarrelFor = 0.f;     // s with him while it stands between them
    std::string mishap;         // went wrong at her work: she will tell him
    // The time she takes (sophia_timing.cpp).
    vf::game::OwnVoice ownVoice;
    float hush = 0.f;           // s left of a silence by the fire that she likes
    bool hushed = false;        // there was one, and she has said nothing since
    float slipAgo = 0.f, leftAt = -1e9f;
    // Her swim (sophia_swim.cpp): the way as a smooth line, the metres to each
    // of its points, and how far along she is (< 0: not swimming).
    std::string swim;            // the action it belongs to
    std::vector<glm::vec2> swimLine;
    std::vector<float> swimLength;
    float swimAt = -1.f;
    float swimDepth = 0.f;       // m of water where she is
    float swimLie = 0.f;         // 0 on her feet .. 1 swimming
    float swimEyes = 1.5f;       // her eyes over the ground, standing
    bool swimDipped = false, swimBack = false, swimPull = false;
    bool intoSea = false;   // called into the water while she is on the beach in her bikini
    float diveAsks = 0.f;   // s it has been the right moment to ask for her course
    float dryIn = 0.f;           // seconds until her hair has dried after it
    // She dives with him (sophia_dive.cpp); `swim` is the action it belongs to.
    enum class DiveStage { Off, Wades, Dives, Back } diveStage = DiveStage::Off;
    vf::game::DiveBuddy buddy;
    float diveFloats = 0.f, diveStand = 0.9f; // 0 on her feet .. 1 carried; her middle over the ground on them (m)
    float diveLie = 0.f, diveUp = 0.f; // 0 upright .. 1 stretched out; 0 under water .. 1 at the surface
    float diveWaits = 0.f;             // s she has waited for him to come in
    bool diveMoves = false, diveUnder = false, divePull = false;
    glm::vec2 diveFrom { 0.f };        // where she went in
    vf::game::SignTalk signs;          // their hand signs
    vf::game::DiveSign signShown = vf::game::DiveSign::None; // the one her hand still has while it comes down
    float signHand = 0.f, signClock = 0.f; // how far her hand is up for it; s in its clip
    float signTurn = 0.f;              // how far she has turned to him for it
    float signBoth = 0.f, signSince = 0.f; // s both have been under; since the last question was settled
    bool signAnswer = false;           // he has just given his
    // The lesson they are at (game/dive_course.hpp); "" = none.
    std::string lessonId;
    vf::game::Lesson lesson;
    vf::game::LessonTurn lessonTurn;   // what it asks of her now
    size_t lessonPoint = 0;            // of its way under water
    float lessonClock = 0.f;           // s, for the swell
    bool lessonSign = false;           // he has just shown her one
    bool lessonDown = false;           // she was under a moment ago
    vf::game::DiveSign lessonShows = vf::game::DiveSign::None; // the one she shows after him,
    float lessonReads = 0.f;           // s for words without a voice
    float lessonShowsFor = 0.f, lessonShaken = 0.f;           // so long yet (s); and s she still has salt in her eyes
    // Under water (sophia_dive.cpp): held on a spot by a script; no clip, not held.
    struct HeldDive {
        glm::vec3 at { 0.f };
        float yaw = 0.f, pitch = 0.f; // degrees
        std::string clip;
    } heldDive;
    // Changing for a swim (sophia_swim.cpp sophiaDressSteer): -1 not dressing,
    // 0 fetch the dressItem from his backpack, 1 to the spot, 2 changing
    // behind the towel he holds up, 3 changing back ashore the same way; with
    // `sun` (sunbathe.cpp) also 4 spreading her towel before the swim, 5 to
    // it after the swim, 6 lying on it, 7 up again and to the spot.
    int dressStage = -1;
    float dressT = 0.f;          // seconds in the current stage
    float dressHeld = 0.f;       // seconds of it with the towel held up for her
    bool towelUp = false;        // he is holding the towel screen for her now
    // Lying on her towel in the sun (game/sunbathe.hpp LieAt; < 0 = not now).
    float sunFloor = 0.f; // height of the ground under her head
    float sunAt = -1.f, sunGoal = 0.f;
    float sunFor = 0.f;          // seconds she has lain
    glm::vec3 sunFrom { 0.f };   // where her hips were when it began,
    float sunYaw = 0.f;          // which way she stood,
    float sunStand = 0.9f;       // and how high her hips are, standing
    float sunShut = 0.f;         // her eyes: 0 open .. 1 shut
    float sunLook = 0.f;         // her head: 0 as she lies .. 1 turned to him
    vf::game::Cuddle cuddle;     // and how near she has moved to him there
    SophiaBag bag;               // her shoulder bag (sophia_bag.cpp)
    // Her round from door to door (sophia_visit.cpp).
    struct Visit {
        std::string order;          // the action it belongs to
        size_t stop = 0, beat = 0;
        float t = -1.f;             // s at the stop (< 0: on her way there)
        float turnFor = 0.f;        // s she has been coming round to the door
        float clipLeft = 0.f;       // s of her motion
        std::set<std::string> been; // the doors she is done with
        std::string hand;           // the clip that closes her right hand
        glm::vec3 door { 0.f };     // where her eyes rest while her hands are at it
        bool withHim = false;       // he was there, at one of them at least
    } visit;
    // Her visit to the outhouse (outhouse_build.cpp).
    struct House {
        enum class Step { Going, Before, In, Turning, Within, Opening, Out, Shutting } step = Step::Going;
        bool on = false;
        bool shut = false;   // she is in there, the hook is on
        bool waited = false; // he was in it: she has said so
        float t = 0.f;       // s at this step
        size_t answers = 0, barged = 0; // which line comes next
    } house;
    float leftHand = 0.f, leftWant = 0.f; // how far her left hand is closed, and shall be
    // What goes on in her (sophia_heart.cpp): s until she may next say so, and
    // what she does meanwhile, standing.
    float heartIn = -1.f;
    std::string act;
    float actFor = 0.f;
    glm::vec2 actFace { 1e9f };
    std::set<std::string> heard; // her recordings that have played: from then on in her own words
    // Out of one pose into the next: where her joints were when the clip changed.
    std::vector<glm::quat> poseLast, poseFrom;
    glm::vec3 poseLastOffset { 0.f }, poseFromOffset { 0.f };
    const void* poseClip = nullptr;
    float poseFade = 0.f;        // seconds of it left
    float poseFadeLength = 1.f;  // of this many
};

// One scripted playthrough (see game_script.cpp for the commands).
struct GameScript {
    struct Step {
        int line = 0;
        std::string text;
    };
    std::vector<Step> steps;
    size_t at = 0;
    float elapsed = 0.f;   // simulated seconds in the current step
    int tick = 0;          // frames in the current step
    int count = 0;         // repetitions done (dig N)
    glm::vec2 lastPos { 0.f };
    float stuckFor = 0.f;
    float closest = 1e9f;  // charge: how near the animal was reached
    int snapIn = -1;       // snaplater: frames until a screenshot, <0 none
    bool finished = false;
    bool passed = false;
    bool console = false; // typed in the console: the end neither quits nor fails the game
};

// The talk between them (game_chat.cpp), whether or not its panel is open. The
// game's own thread owns it, all but the mail.
struct SophiaTalk {
    enum class Turn { Rest, Listening, Thinking, Speaking };
    enum class Voice { Coming, Ready, None };
    struct Sentence {
        int number = 0;          // of this answer; below 0: a line of her own beside it
        std::string text, wav;   // its recording ("" in a scripted run: silence)
        std::string feel;        // how she feels as she says it (sophia.feelings; "" = nothing said about it)
        Voice voice = Voice::Coming;
        float waited = 0.f;      // s since its turn came
        float comesIn = -1.f;    // a canned one: s until its voice is there
        bool shown = false;      // its text is on screen
        size_t line = 0;         // where, in chatLog
        float pause = -1.f;      // s until she says it (< 0: not thought about yet; sophia_timing.cpp)
    };
    // Something has happened while she spoke: what she says instead, after a breath.
    struct Startle {
        std::string line;
        float in = 0.f;
        bool leaves = false;     // he walked away from her: the talk is over
    };
    // What the worker has ready (under chatMtx).
    struct Mail {
        struct Recording {
            int number = 0;
            std::string wav, problem;
        };
        std::vector<Sentence> sentences;
        std::vector<Recording> voices;
        bool whole = false;            // nothing more will come
        bool broke = false;            // ... though she was not done, or had nothing to say
        std::string action = "none", he, problem;
    };
    Turn turn = Turn::Rest;
    float quiet = 1e9f;          // s since the last word of either
    bool open = false;           // a talk is on, until they have been quiet for a while
    bool hisWords = false;       // he has said something of his own in it
    bool waiting = false;        // he has said something she has not begun to answer
    bool whole = true;           // her answer has come to its end
    bool broke = false;          // ... before she was done, or without a word
    std::string action = "none"; // the deed that goes with it
    std::string his, he;         // the words of his it answers, and how they came across ("" = not said)
    bool unjudged = false;       // ... and that has not been counted yet
    size_t judgesTo = 0, judgedTo = 0; // lines of chatLog: up to where this answer counts, and what has been counted
    std::map<std::string, std::string> noes, firsts; // canned: what she says instead of a deed she will not do, or not yet
    std::string feel;            // how she felt with her last words (sophia.feelings; "" = they carried none)
    float feltAgo = 0.f;         // s since they ended
    bool woken = false;          // his words woke her: she is cross in her next answer
    std::string cutOff;          // her sentence he cut short, for the next prompt
    std::string brokeOff, brokeWhy; // the one she broke off herself, and because of what
    std::optional<Startle> startled;
    bool resumes = false;        // ... and takes up again when it is quiet
    float thinks = 0.f;          // s from his last word to her first
    float sinceHis = 1e9f;       // s since that word
    bool holds = false;          // she has the words and takes her time
    bool hesitated = false;      // once in an answer
    float apartAt = 0.f;         // m between them when she began to speak
    bool tellsHurt = false;      // in this answer she says what has hurt her
    std::string problem;         // why no answer or no voice came (shown in the panel)
    std::deque<Sentence> sentences; // still to be said
    std::string sounding;        // the voice line (without "voice:") she is saying now
    std::string soundingText;
    size_t soundingLine = 0;     // in chatLog
    int voiceSlot = 0;           // her recordings take turns: sophia_live_0..7
    std::chrono::steady_clock::time_point askedAt {};
    bool timed = true;           // the log has the time to her first word
    // What she means to say and is finding her own words for. If no model
    // finds them in time, it is said as it was written.
    struct Meant {
        std::string line;               // as written
        std::string facts;              // of a scene: what he has to learn ("" = a remark)
        bool asked = false;
        float waited = 0.f;             // s of silence
    };
    std::optional<Meant> meant;
    std::string owed;            // facts of a scene she has not told to the end
    std::string owedLine;        // ... as written
    std::vector<std::string> owedVoice; // ... and its recordings
    int ownLines = 0;            // lines of her own given to the voice (numbered from -1 down)
    std::string hurt;            // his unkindness she is answering: she goes when she has
    size_t unanswered = 0;       // his lines since she last answered
    bool begun = false;          // something of this answer has been said
    size_t asked = 0;            // ... of them in the last request
    std::string told;            // all that the last request told her (for the scripts)
    std::array<char, 512> field {}; // what he is typing in the panel
    float followAt = -1.f;       // s of quiet after which she adds something, < 0 not
    bool followed = false;       // she has, since his last word
    Mail mail;
    // Scripted runs: the answers of a model that is not there.
    std::deque<std::string> canned;
    bool wantsCanned = false;
    float voiceLag = 0.f;
};

// Her voice for an answer is made beside the answers (game_chat.cpp), one
// sentence after another: neither a slow voice nor one that is still loading
// holds up her next answer.
struct SophiaVoice {
    struct Job {
        uint64_t gen = 0; // of the answer (chatGen)
        int number = 0;
        std::string text;
        vf::game::SophFeelDef feel; // how it is to sound
    };
    std::thread thread;
    std::mutex mtx;
    std::condition_variable wake;
    std::deque<Job> jobs;
    bool over = false;
};

struct GameMessage {
    std::string text;
    float ttl = 0.f;
};

// A placed sound of the scenery while the game runs (game_audio.cpp).
struct GameEmitter {
    std::string layerFile; // the micro object that carries it, if any
    float timer = 0.f;     // seconds until its next call
};

// What he hears of his surroundings (game_room.cpp), kept fresh a few rays a frame.
struct GameEars {
    std::vector<glm::vec3> ways;            // the directions looked along in turn
    std::vector<vf::audio::RoomRay> rays;   // what they last met
    size_t nextRay = 0, nextSource = 0, nextHer = 0;
    glm::vec3 at { 1e9f };                  // where they were cast from
    vf::audio::Room room;
    std::vector<float> walls;               // per emitter: how much of it is behind walls
    std::array<bool, 5> herBlocked {};      // the ways to her mouth and close round it
    float herWall = 0.f;
    float outdoors = 1.f;                   // how much of what is outside comes in, 1 = he is outside
    bool wayOut = false;                    // indoors: a door stands open
    glm::vec2 shoreFrom { 1e9f }, shoreAim { 0.f }, shore { 0.f }; // looked for from, found, heard from
    bool shoreFound = false;
    float windTime = 0.f;
};

struct GameRuntime {
    bool active = false;
    bool worldReady = false;  // the player has been placed in the loaded world
    bool prepareWorld = false;// a new game still has to paint beacon + marks
    bool quit = false;
    int exitStatus = 0;

    vf::game::GameData data;
    vf::game::GameState state;
    vf::game::Player player;
    std::string root;         // scenery folder
    std::string saveDir;                 // the folder of the slot played
    std::string saveBase;                // slot 1's folder is saves/slot1, or VF_SAVE_DIR
    int slot = 1;
    std::vector<std::string> slotText;   // what the Saved games screen says of each

    GameScreen screen = GameScreen::Intro;
    std::string restText; // what the rest offer says (the place's restText; empty: the lamp's)
    bool restNight = false; // it is for the night, not until dusk
    // where Options and "start over?" return to
    GameScreen optionsBack = GameScreen::Paused;
    GameScreen confirmBack = GameScreen::Paused;
    bool started = false;     // there is progress to continue
    vf::game::Settings settings;
    std::mutex voiceSettingsMtx; // settings.ttsProvider/ttsVoice: chosen in Options, read by the voice threads
    std::string settingsFile;
    bool prevFullscreen = false;
    // fullscreen that never shows a frame is left for this run (the saved
    // setting stays); asking for fullscreen again clears it
    vf::game::PresentWatch presentWatch;
    bool fullscreenRefused = false;
    // crosshair targets, refreshed every playing frame
    int targetDoor = -1; // a hinged micro object under the view
    std::string targetItem, targetInteract, prompt;
    // A person in front of the player (her layer's name) and, once E is
    // pressed, what can be said or done with her (interactable ids).
    std::string targetPerson;
    std::vector<std::string> choices;
    // The test console: a line of script commands, run at once (game_script.cpp).
    bool console = false, prevConsole = false;
    std::vector<std::string> consoleLog;
    int consoleShow = -1; // scroll this line to the top once (an answer longer than the box)
    bool consoleToEnd = false;
    float consoleTop = 0.f;       // where it begins: below the quest (px)
    void consoleSay(const std::string& s)
    {
        consoleLog.push_back(s);
        if (consoleLog.size() > 200)
            consoleLog.erase(consoleLog.begin());
    }
    int choiceHover = -1; // the one the pointer is over in the ring
    bool targetWell = false; // the unfinished well is in view
    int targetBlock = 0;     // which chopping block (targetSpot 8)
    int targetSpot = 0;      // 1 table, 2 barrel, 3 fire pit, 4 cook, 5 log pile, 6 kitchen stove, 8 a log for the block, 9 the axe back, 10 rain barrel, 11 hang the pot, 12 eat from it, 13 a bite for her, 14 a log of a felled tree, 15 a log for the outhouse, 16 hay, 17 an animal
    bool sitting = false;    // seated by the fire (spot 5); movement/jump stands
    glm::vec3 sitPos { 0.f }; // feet position while seated
    float sitYaw = 0.f;      // facing while seated (toward the fire)
    // On his own towel beside her (sunbathe.cpp): `sitting` too, and how far
    // down he is (game/sunbathe.hpp LieAt; < 0 = not on it).
    float lieAt = -1.f, lieGoal = 0.f;
    float cuddleYaw = 0.f, cuddlePitch = 0.f; // where he looked as she kissed him there
    bool cuddleLooks = false;                 // his view is with her for it
    bool towelsSpread = false; // he has laid both towels on the beach himself (gameTowels)
    glm::vec3 lieFrom { 0.f }; // his eyes when it began
    float lieYaw = 0.f;        // the way he faced then (the body's heading)
    float sitSide = 1.f;     // on the log: which of its two places (App::fireSeat)
    float work = 0.f;       // 0 the tool carried .. 1 at work with it
    float carry = 0.f;      // 0 arms hanging .. 1 the tool held in view
    float torchUp = 0.f;    // the same for the torch in the left hand
    float heldStroke = -1.f; // a script holds the stroke at this share (captures); < 0 = off
    float nutT = -1.f;      // seconds into breaking a coconut open; < 0 none
    glm::vec3 nutPos { 0.f };
    float nutPitch = 0.f;   // where the player looked before
    float offerT = -1.f;    // seconds into holding that cob out to Sophia; < 0 not, or not yet
    float offerStep = 0.f;  // s he has waited to offer it, then s of the step towards her
    bool offerWalk = false; // that step
    bool offered = false;   // she has had her bite of this one
    int thanked = 0;        // which of her thanks comes next
    std::string roastFor;   // the item he grills for her; empty: for himself
    glm::vec3 cobTip { 0.f }, cobAlong { 0.f, 1.f, 0.f }; // the cob he holds out: its tip, and the way up the stick
    float roastT = -1.f;    // seconds into holding a cob into the fire on its stick; < 0 none
    float simmerT = 0.f;    // seconds the pot over the fire has simmered (flag "pot:boils")
    float splitT = -1.f;    // seconds since a round of wood fell apart
    std::vector<vf::game::WoodTree> wood; // the trees that can be felled
    struct Falling {
        int tree = 0;  // WoodTree::id
        float t = 0.f; // s since the last blow
    };
    std::vector<Falling> falling;
    // the outhouse (outhouse_build.cpp): its parts among the micro objects and the log each came with,
    std::vector<std::pair<size_t, int>> houseParts;
    std::string houseSays, houseFeel, houseNo; // her words that wait for quiet; the place she last said no to
    float houseNoAt = -1e9f, houseAsks = 0.f;  // when that was; s of quiet before she asks for one
    vf::game::Nailing nailing;                 // he drives nails into the log he has just put there
    float knocked = 0.f, houseAnswer = 0.f;    // s his knock still counts; s until she answers it
    struct Care { // his hand on an animal (animals_care.cpp)
        enum class Kind { Stroke, Feed, Milk } kind = Kind::Stroke;
        float t = -1.f, seconds = 0.f; // -1: not now
        int animal = -1;               // its micro world
        glm::vec3 at { 0.f };          // the place on its coat, in its own frame
        glm::vec3 hand { 0.f };        // where the hand is
        bool walk = false;             // still a step away from it
    } care, careWants;                 // (what the one looked at wants: targetSpot 17)
    struct Milking { // Sophia at one of them (milking.cpp)
        int animal = -1;          // its micro world; without an order: the one she would go to
        float side = 0.f;         // -1, 1: the flank she comes to; 0: not chosen
        bool round = false;       // she has tried the other one
        bool stands = false;      // it waits for her
        float at = 0.f;           // s she has been at it
        int pulls = 0;            // so far
        glm::vec3 udder { 0.f };  // where her hands go
        float left = 0.f;         // s until she gets up
        float turn = 0.f;         // of the pulling, in circles
        float rate = 0.f, flank = 0.f, off = 0.f, squeeze = 0.f; // how fast she pulls; how far a hand lies on its flank, or both are away; and how far they work
        glm::vec3 coat { 0.f };   // the place on its flank
        float woo = 0.f;          // s she has been winning it over
        float offer = 0.f;        // how far she holds the carrot out to it
        glm::vec3 carrot { 0.f }, mouth { 0.f }; // where, and what it is held towards
        bool offersLeft = false;  // in her left hand
        float lean = 0.f;         // radians she leans back, or her head would be in its flank
        bool looksUp = false;     // at him, not at her hands
        bool teaches = false;     // he has not had the lesson yet
        vf::game::MilkLesson lesson;
    } milking;
    vf::game::WaterRings rings; // on the water, from whoever moves in it (swim_rings.cpp)
    float ringIn[2] {};         // s until the next: hers, his
    glm::vec3 ringAt { 0.f };   // where her chest was a frame ago
    std::map<std::string, vf::game::Young> young; // by layer
    struct Building { // Sophia at the outhouse (sophia_build.cpp)
        int tree = -1, log = -1; // the one she goes for
        int laid = 0;            // since she set out
        int struck = 0;          // blows of her hammer
        bool put = false;        // the one she nails now is in its place
        float told = -100.f;     // when he was told that he is in her way
    } building;
    uint32_t youngSeed = 77u;
    enum class StrayAt { Unknown, Home, Out } strayAt = StrayAt::Unknown; // the sheep that strays: where it was put
    std::vector<glm::vec2> strayTrail;      // the way he went ahead of it: it comes after on that
    float strayAsks = 0.f, strayHint = 0.f; // s of quiet before she misses it; until he says again that it wants hay
    int targetTree = 0, targetLog = 0; // the log looked at (targetSpot 14)
    std::set<int> dressed; // trees whose cards are not as the tool made them
    float sprouted = -1e6f; // hours lived when the stumps' shoots were last drawn
    int splitBlock = 0;     // ... and on which chopping block
    vf::game::GoalWatch goalWatch; // how long he has looked for the next step
    float openingTalkIn = -1.f; // until the first talk starts by itself; < 0 none
    bool sophiaFireSit = false; // she has taken the seat beside the player
    std::string sophiaReactId;   // reaction currently in flight (empty = none)
    std::map<std::string, float> sophiaReactCooldown; // reaction id -> last trigger time
    float sophiaDrying = 0.f;   // seconds she has sat by the burning fire, wet
    bool sophiaSteering = false; // fire-sit steering set her Command::Walk (reset on stand)
    // Live conversation with Sophia (game_chat.cpp): Gemma4 brain off-thread,
    // Chatterbox voice from the local GPU server, a sentence at a time.
    bool chatting = false;        // the panel is open: his keys are for typing
    bool talkLine = false;        // the one line is open (T): he types, and may walk on
    bool talkWalks = false;       // he does
    bool talkKeyHeld = false;     // the key that opened it has not come up yet
    bool naming = false;          // he is typing his name (menu)
    std::vector<std::pair<std::string, std::string>> chatLog; // speaker, text
    SophiaTalk talk;
    bool paced = false;           // script `pauses on`: she takes her time in this run, too
    uint64_t chatGen = 0;         // bumped when an answer is no longer wanted: its worker stops (chatMtx)
    bool chatWorkerAlive = false; // worker thread still running (chatMtx); never joined while it is
    std::thread chatThread;
    SophiaVoice voice;
    // They are talking: she starts nothing else meanwhile.
    bool inTalk() const { return chatting || talkLine || talk.open; }
    // She owes him a word or is saying one: she stays and looks at him.
    bool herTurn() const
    {
        return talk.turn == SophiaTalk::Turn::Thinking || talk.turn == SophiaTalk::Turn::Speaking;
    }
    std::mutex chatMtx;
    int chatTtsPid = -1;          // TTS server child pid (-1 = not spawned)
    EmbedServer embedServer;      // sophia_sense.cpp
    // Embedding-model guard (game_chat.cpp): while the game runs, embedding
    // models reloaded by other clients are unloaded again; on exit the ones
    // loaded at start are restored. Empty/zero = guard not running.
    std::thread embedGuardThread;
    std::atomic<bool> embedGuardStop { false };
    std::vector<std::string> embedModels;    // every embedding id (guard set)
    std::vector<std::string> embedWasLoaded; // loaded at start (restore set)
    std::string embedSupervisorUrl, embedSupervisorKey;
    std::string embedKeep; // the memory embeddings' model: the guard leaves it loaded
    bool embedGuardOn = false;
    SophiaMind mind;         // her orders and her own initiative (sophia_mind.cpp)
    std::atomic<bool> ttsStop { false }; // the game is ending: nobody waits for a server any more
    std::mutex ttsMtx;       // one TTS server, however many threads ask
    std::string chatMock;            // script `chat mock JSON`: the model's answer from now on
    // Is the AI chat there (sophia_close.cpp)? -1: found out by asking its server
    int chatForced = -1;
    float chatAskIn = 0.f;
    std::atomic<int> chatMissed { 0 };
    std::atomic<bool> chatAsking { false };
    std::thread chatAskThread;
    bool giving = false;     // the bag is open to give her something out of it
    int gaveCount = 0;
    int grassStrokes = 0;    // spade strokes without a well yet (for a hint)
    std::string hint; // why the thing in view cannot be taken yet
    std::string noteTitle, noteText; // the paper being read
    bool noteFromBag = false;        // read again out of the bag: closing goes back there
    std::map<size_t, float> propOpen; // props that slide or swing: 0 shut .. 1 open, by their place in the list
    std::vector<GameMessage> messages;
    std::vector<GameMessage> said; // the lines spoken lately (the scripts ask for them)
    std::string winText;

    // input edges
    bool prevUse = false, prevDig = false, prevTorch = false, prevPause = false;
    bool prevDrink = false, prevMeal = false, prevBag = false, prevBook = false;
    bool prevCall = false, prevTalk = false, prevSex = false;
    vf::game::ToolButton toolButton;
    int prevSlot = 0;
    int prevPadWheel = 0; // a bumper changes the tool once per press
    // the tool in the hand: seconds since the last blow, and the held models
    // (micro worlds of the items' `held` files, parked until they are shown)
    float swing = 9.f;
    std::map<std::string, size_t> heldWorld; // item id -> micro world index
    std::map<std::string, size_t> propWorld; // prop id -> micro world index
    std::vector<char> microIsHeld;           // per micro world
    float digCooldown = 0.f;
    std::string bookSel; // the mission shown in the mission book
    float stepAccum = 0.f;    // metres walked since the last footstep
    float autosaveIn = 5.f;
    float time = 0.f;
    // the scenery's emitters, parallel to data.audio.emitters
    std::vector<GameEmitter> emitters;
    GameEars ears;
    // the file of the layer an interactable follows, parallel to
    // data.interactables (empty for a fixed point, like an emitter's)
    std::vector<std::string> interactLayerFile;
    std::mt19937 rng { 11u };
    GameScreen heardScreen = GameScreen::Win; // for what starts with a screen
    std::string showPage; // Options page to open ("picture", "sound"), once
    bool wasInWater = false, wasUnder = false;
    bool running = false; // moving at a run: the animals take fright
    float winDelay = -1.f;    // seconds until the win panel, < 0 = none
    // The first-person kiss staging (game_mode.cpp): seconds left of the
    // scripted move to her face and back; the from-pose is the trigger frame.
    bool staging = false;
    // After the bed: she gets out of it (seconds into it; < 0 = not now). She
    // sits up at the bed's edge, then stands beside it on the loft floor.
    float bedRise = -1.f;
    glm::vec3 bedRiseHips { 0.f };   // her eyes where she lay, when it began
    // Not in love, the loft bed is hers: she sleeps in it alone and sends him
    // to the kitchen (seconds she has lain there; < 0 = not in it). He resting
    // anywhere, or the night running long, gets her up again (bedRise).
    float herBed = -1.f;
    bool herLieIn = false; // morning, and she sleeps on until she is rested
    bool herNightWithHim = false; // they slept side by side: she does not mind being woken
    bool herWoken = false;        // he has just spoken to her in her sleep (App::sophiaWoken)
    float herWokenAt = -1e9f;     // g.time of it
    float stagingT = 0.f;
    float stagingLen = 6.5f;
    vf::game::StageKind stagingKind = vf::game::StageKind::Kiss;
    // His arm round her shoulders stays until he lets go (E, or walking off)
    // or she slips out of it; meanwhile he may look about a little.
    bool armHold = false;
    bool armHers = false;          // she has leaned on him of her own accord
    bool armLeft = false;          // it is his left arm: she sits on that side of him
    bool hisSeatKnown = false;     // seated beside her: the places on his near side that follow
    // In love, she goes on from his shoulder and lies down with her head on his lap.
    float lap = 0.f;               // how far she has
    bool lapNext = false;          // she will, once she leans on him
    float leansFor = 0.f;          // s she has leaned on him
    float heldLap = -1.f;          // a script holds it at this share
    glm::vec3 hisLapHead { 0.f };  // the middle of her head on his thigh
    glm::vec3 hisShoulder { 0.f }, hisKnee { 0.f }, hisLap { 0.f }; // (joint; top of the thigh by the knee; over the thigh, between them)
    glm::vec3 herPalms[2] { glm::vec3(0.f), glm::vec3(0.f) }; // where her hands are now: right, left
    int bodyWorld = -1;       // his own body among the micro objects, while it is seen
    glm::vec3 herTop { 0.f }; // the joint of her far shoulder
    glm::vec3 armOn { 0.f }, armOut { 0.f }, armDown { 0.f }; // her far upper arm: where his hand goes, its outside, its way down
    float armLookYaw = 0.f, armLookPitch = 0.f;
    float sitRest = 0.f;             // the free hands on the knees, seated
    float soleY = 0.f;    // where the soles of his body are (m)
    bool splitHinted = false;        // "no log to split" said for this hold
    float stagingWait = 0.f;         // how long he has waited for her to turn to him
    float heldKiss = -1.f;           // a script holds the shot at this share of it
    // The beach straddle: her blend from the towel to sitting over him, and
    // the hold/release of that pose. The sun cycle is frozen for the scene.
    float straddle = 0.f;            // 0 = lying on her towel, 1 = mounted
    float straddleFor = 0.f;         // seconds the mounted pose has been held
    bool straddleHold = false;       // E, movement or patience releases it
    float heldStraddle = -1.f;       // a script pins her blend for captures
    float straddleSunGoal = 0.f;     // her towel cycle to restore afterwards
    // Ctrl+X, hidden: once mounted she goes on from the kiss. sexPhase eases
    // 0..1 (pose rock + variant flip at 0.5); sexWanted is the chord's toggle.
    float sexPhase = 0.f;
    bool sexWanted = false;
    float sexTime = 0.f;             // s spent in the phase (rock clock)
    bool sexNaked = false;           // the bed:naked variant is on her now
    float heldSex = -1.f;            // a script pins the phase for captures
    vf::game::BedKiss bedKiss; // K in the loft bed
    bool prevKiss = false;
    unsigned calls = 0;    // how often he has called her (which of his lines is next)
    float pushT = 0.f; // s left of her pushing him away
    std::string sceneryPrompt; // game.json's system prompt of hers, as it was loaded
    bool herArms = false; // she came for this kiss or hug: her arms go round him
    // A script's own camera (`camera`): pictures from a place and with a lens the
    // player does not have, to compare with a reference picture; no HUD in them.
    struct ShotCam {
        bool on = false;
        glm::vec3 pos { 0.f }, at { 0.f };
        float tanHalf = 0.f; // half the picture's height at distance 1; 0 = the game's lens
        float roll = 0.f;    // rad
    } shotCam;
    vf::game::KissShot shot;         // this frame's
    glm::vec3 kissEyes { 0.f };      // the middle between her eyes, in the world
    glm::mat3 kissHead { 1.f };      // her head: toward the view's right, up, the way she faces
    glm::vec3 kissLook { 0.f };      // what her head turns to meanwhile
    // Sophia's work cycle (sophiaWorkTick): game-hours since her last job,
    // when the next is due, and the undelivered result she hands over when
    // the player comes back to her. Not persisted in v1 (a save/load drops
    // one pending gift; the cycle simply runs again).
    float sophiaWorkT = 0.f;
    float sophiaNextWork = 0.f;
    uint32_t sophiaWorkSeed = 6789;
    std::string sophiaPendingLine, sophiaPendingMsg, sophiaPendingItem;
    int sophiaPendingWood = 0;
    int sophiaPendingStones = 0;
    bool sophiaPendingMilk = false;
    bool sophiaPendingWater = false;
    // she has something to hand over (or tell) once she is back with him
    bool sophiaBrings() const { return !sophiaPendingLine.empty() || !sophiaPendingMsg.empty(); }
    // Clef steering (sophia_ai.cpp): async topic choice, cached by state hash.
    std::shared_ptr<vf::ai::OllamaClient> sophiaClient;
    std::thread sophiaSteerThread;
    std::mutex sophiaSteerMtx;
    std::string sophiaSteerId;
    std::string sophiaSteerPendingOffer; // guarded by sophiaSteerMtx; the stats
                                         // are applied on the main thread
    std::string sophiaSteerHash;
    float sophiaSteerAge = 1e9f; // seconds since the last completed query
    bool sophiaSteerBusy = false;
    bool sophiaSteerFailed = false; // no answer last time: leave the server be for a while
    std::string sophiaSteerServer;  // the address, model and key the client was made for
    glm::vec3 stagingFromPos { 0.f };
    float stagingFromYaw = 0.f, stagingFromPitch = 0.f;
    std::string stagingLayerFile; // her micro layer file (the face follows it)
    int stagingBehaviour = -1;    // m_microBehaviours index of her, or -1

    // A new game / slot load: the next micro load puts Sophia back at her
    // authored home on the sand (sitting), instead of carrying her old walk.
    bool sophiaHomeOnLoad = false;
    // a sun change asked for a world reload that has not landed yet
    bool reloadPending = false;
    // light upload bookkeeping (torch over the base set)
    uint64_t lightSerial = 0;
    bool torchApplied = false;
    int glowApplied = 0;       // the fires whose glow is in the light list (bit 0 the stove, 1 the pit)

    GameScript script;
    bool scripted = false;
    bool headless = false;

    vf::audio::AudioEngine audio;
    std::unique_ptr<GameFilm, GameFilmDelete> film; // from his name to its end
    bool letGo = false; // the key that ended it is still down
    float fadeIn = 0.f; // seconds until the view is wholly back after it
    // gameSay: when each event was last spoken (real seconds) and which line is next
    std::map<std::string, double> saidAt;
    std::map<std::string, size_t> saidNext;
    // sophiaReact: how often each reaction's fallback was spoken (its recorded
    // `lines` are taken in turn, then held on the last; session-only, like saidNext)
    std::map<std::string, size_t> reactNext;
    // diving: the breath left (1 = full), whether it ran out, and how long the head was under
    float air = 1.f;
    bool panic = false;
    float underTime = 0.f;
};

} // namespace app
} // namespace vf
