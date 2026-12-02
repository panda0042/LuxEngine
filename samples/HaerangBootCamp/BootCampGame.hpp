#pragma once

#include <LuxEngine/Core/Math.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

// 미니 해랑이 해병대 훈련소: 화면과 상관없는 순수 규칙. 단위 테스트할 수 있다.
//
// 입소식 → 유격 장애물 코스 → IBS 상륙 → K2 사격 → 수류탄·연막탄 → 수료식
namespace BootCamp {
using LuxEngine::Vec3;

enum class Stage { Title, Entry, Course, Boat, Range, Grenade, Graduation };
constexpr int ScoredStages = 5; // 입소·유격·IBS·사격·투척

std::string_view StageName(Stage stage);

// 한 프레임 입력. 키보드·마우스·자동 조종이 모두 이 모양으로 들어온다.
struct Controls {
    bool action = false, actionDown = false, actionUp = false; // 스페이스·왼쪽 클릭
    bool crouch = false;                                       // C: 포복·엎드려 (눌림)
    bool pin = false;                                          // E: 안전핀
    bool forward = false;                                      // W: 달리기
    bool left = false, right = false;                          // A/D (눌림, 줄 오르기 교대)
    double steer = 0;                                          // A/D 축 -1..1
    double lookX = 0, lookY = 0;                               // 조준 변화(라디안)
    bool steady = false;                                       // Shift·오른쪽 클릭: 숨 참기
};

enum class Cue {
    Whistle,
    Command,
    Good,
    Bad,
    Step,
    Jump,
    Land,
    Climb,
    Thud,
    Crawl,
    Wobble,
    Fall,
    RopeGrab,
    Bell,
    Beat,
    Stroke,
    Perfect,
    Wave,
    Broach,
    Beach,
    Shot,
    Hit,
    Bullseye,
    Miss,
    TargetUp,
    Pin,
    Spoon,
    Throw,
    Bounce,
    Explosion,
    Smoke,
    Cover,
    Cheer,
    Fanfare,
    Click,
};

// ------------------------------------------------------------------ 입소식
// 교관 구령(차렷·경례·바로·함성)에 맞춰 반응 시간을 잰다.
class EntryDrill {
public:
    enum class Order { Attention, Salute, Release, Shout };
    static constexpr int Orders = 4;
    void Reset(std::mt19937& rng);
    void Step(const Controls& c, double dt, std::vector<Cue>& cues, std::string& message);

    bool Done() const {
        return done_;
    }

    int Score() const;

    bool Waiting() const {
        return !called_;
    } // 구령 전 대기

    int Index() const {
        return index_;
    }

    Order Current() const {
        return Order(std::min(index_, Orders - 1));
    }

    double SinceCall() const {
        return sinceCall_;
    }

    // 지금 해랑이가 취하는 동작(0 열중쉬어, 1 차렷, 2 경례, 3 함성)
    int Posture() const {
        return posture_;
    }

    const std::array<double, Orders>& Reactions() const {
        return reactions_;
    }

    int Mistakes() const {
        return mistakes_;
    }

private:
    std::array<double, Orders> reactions_{};
    std::array<double, Orders> delays_{};
    int index_ = 0, posture_ = 0, mistakes_ = 0;
    double wait_ = 0, sinceCall_ = 0, after_ = 0;
    bool called_ = false, done_ = false;
};

// ------------------------------------------------------------------ 유격 장애물
enum class Obstacle { Tires, Wall, Wire, Beam, Rope, Finish };

struct CourseSection {
    Obstacle type;
    double start, length;
};

const std::vector<CourseSection>& CourseLayout();
constexpr double CourseLength = 138;

class Runner {
public:
    enum class Mode { Run, Air, Climb, Crawl, Beam, Rope, Stumble, Fallen, Done };
    void Reset(double skill = 1);
    void Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>* cues,
              std::string* message);

    double S() const {
        return s_;
    } // 코스 진행 거리(m)

    double Height() const {
        return y_;
    } // 땅에서 뜬 높이(점프·줄·벽)

    double Speed() const {
        return speed_;
    }

    double Balance() const {
        return balance_;
    } // 평균대 -1..1, 넘으면 낙하

    double RopeHeight() const {
        return rope_;
    } // 줄 오른 높이

    double ModeTime() const {
        return modeTime_;
    }

    double Elapsed() const {
        return elapsed_;
    }

    double Lean() const {
        return lean_;
    } // 평균대에서 몸 기울기(라디안)

    Mode GetMode() const {
        return mode_;
    }

    int Penalties() const {
        return penalties_;
    }

    const CourseSection* Section() const; // 지금 있는 장애물 구간(없으면 nullptr)
    const CourseSection* Next() const;    // 앞으로 만날 장애물

    // 자동 조종: skill 0..1(1이면 거의 완벽). 동기와 캡처에 쓴다.
    Controls Autopilot(std::mt19937& rng, double dt);

private:
    void Enter(Mode mode);
    Mode mode_ = Mode::Run;
    double s_ = 0, y_ = 0, vy_ = 0, speed_ = 0, balance_ = 0, balanceVel_ = 0, rope_ = 0,
           modeTime_ = 0, elapsed_ = 0, lean_ = 0, skill_ = 1, resume_ = 0;
    int penalties_ = 0, lastStep_ = 0, lastRopeHand_ = 0;
    bool wallReady_ = false;
    double autoTimer_ = 0;
    int autoHand_ = 1;
};

// ------------------------------------------------------------------ IBS 상륙
class Boat {
public:
    static constexpr double StartDistance = 150, Beat = .8;
    void Reset();
    void Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>& cues,
              std::string& message);

    double Distance() const {
        return distance_;
    } // 해안까지 남은 거리

    double Speed() const {
        return speed_;
    }

    double Heading() const {
        return heading_;
    } // 0이면 해안 정면. +는 오른쪽

    double WaveAngle() const {
        return waveAngle_;
    } // 다가오는 큰 파도의 방향

    double WaveEta() const {
        return waveEta_;
    } // 파도가 닿기까지(초)

    double BeatPhase() const {
        return beatPhase_;
    } // 0..1, 0이 박자

    int Count() const {
        return count_;
    } // 1,2 구령 번호

    double StrokePhase() const {
        return strokePhase_;
    }

    double Roll() const {
        return roll_;
    }

    double Elapsed() const {
        return elapsed_;
    }

    bool Landed() const {
        return landed_;
    }

    double LandTime() const {
        return landTime_;
    }

    int Perfects() const {
        return perfect_;
    }

    int Strokes() const {
        return strokes_;
    }

    int Broaches() const {
        return broaches_;
    }

    int Score() const;

    std::string_view LastGrade() const {
        return grade_;
    }

    double GradeTime() const {
        return gradeTime_;
    }

    Controls Autopilot() const;

private:
    double distance_ = StartDistance, speed_ = 0, heading_ = 0, drift_ = 0, beatPhase_ = .5,
           strokePhase_ = 1, roll_ = 0, rollVel_ = 0, elapsed_ = 0, waveAngle_ = 0, waveEta_ = 6,
           gradeTime_ = 9, landTime_ = 0, thrust_ = 0;
    int count_ = 1, perfect_ = 0, strokes_ = 0, broaches_ = 0, beats_ = 0;
    int lastBeatPressed_ = -9;
    bool landed_ = false;
    std::string grade_;
};

// ------------------------------------------------------------------ K2 사격
struct Target {
    double distance;   // 사선에서 표적까지(m)
    double x;          // 좌우 위치(m)
    double up = 0;     // 0 누움 … 1 섬
    double window = 4; // 서 있는 시간
    double clock = 0;
    bool hit = false, done = false, active = false;
    int ring = 0; // 맞은 점수 고리(7..10)
};

class Range {
public:
    static constexpr int Rounds = 20, Targets = 10;
    static constexpr double EyeHeight = 1.05, BoardWidth = .62, BoardHeight = .9,
                            BoardCenter = 1.15; // 표적판 가운데 높이
    void Reset(std::mt19937& rng);
    void Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>& cues,
              std::string& message);

    // 조준(라디안). yaw +는 오른쪽, pitch +는 위
    double Yaw() const {
        return yaw_ + swayX_ + kickX_;
    }

    double Pitch() const {
        return pitch_ + swayY_ + kickY_;
    }

    double AimYaw() const {
        return yaw_;
    }

    double AimPitch() const {
        return pitch_;
    }

    double Breath() const {
        return breath_;
    } // 숨 참기 남은 양 0..1

    bool Holding() const {
        return holding_;
    }

    double Kick() const {
        return kick_;
    } // 반동 0..1

    int Ammo() const {
        return ammo_;
    }

    int Hits() const {
        return hits_;
    }

    int Points() const {
        return points_;
    }

    bool Done() const {
        return done_;
    }

    double SinceShot() const {
        return sinceShot_;
    }

    const std::array<Target, Targets>& GetTargets() const {
        return targets_;
    }

    int ActiveTarget() const {
        return current_;
    }

    Vec3 LastImpact() const {
        return impact_;
    } // 사선 기준 (x, y, -거리)

    bool LastWasHit() const {
        return lastHit_;
    }

    int Score() const;
    Controls Autopilot() const;
    // 사선 기준 좌표에서 조준선이 거리 d 평면을 지나는 점
    static Vec3 AimPoint(double yaw, double pitch, double distance);

private:
    std::array<Target, Targets> targets_{};
    double yaw_ = 0, pitch_ = 0, swayX_ = 0, swayY_ = 0, kickX_ = 0, kickY_ = 0, kick_ = 0,
           breath_ = 1, swayTime_ = 0, sinceShot_ = 9, gap_ = 0, intro_ = 2.2;
    int ammo_ = Rounds, hits_ = 0, points_ = 0, current_ = -1, next_ = 0;
    bool holding_ = false, done_ = false, lastHit_ = false;
    Vec3 impact_{};
};

// ------------------------------------------------------------------ 수류탄·연막탄
class Throwing {
public:
    enum class Phase {
        Brief,
        Pin,
        Charge,
        Flight,
        Cover,
        Blast,
        SmokeBrief,
        SmokeCharge,
        SmokeFlight,
        Smoke,
        Done
    };
    static constexpr double Fuse = 3.6, PitDistance = 22;

    static Vec3 PitCenter() {
        return {0, 0, -PitDistance};
    }

    static Vec3 SmokeMark() {
        return {-7, 0, -13};
    }

    void Reset();
    void Step(const Controls& c, double dt, std::vector<Cue>& cues, std::string& message);

    Phase GetPhase() const {
        return phase_;
    }

    double PhaseTime() const {
        return time_;
    }

    double Power() const {
        return power_;
    }

    double Aim() const {
        return aim_;
    } // 좌우 방향(라디안, +오른쪽)

    Vec3 Position() const {
        return pos_;
    } // 참호 앞 사선 기준 위치

    Vec3 Velocity() const {
        return vel_;
    }

    bool PinOut() const {
        return pinOut_;
    }

    bool Released() const {
        return released_;
    }

    bool SmokeStage() const {
        return phase_ >= Phase::SmokeBrief;
    }

    double FuseLeft() const {
        return fuse_;
    }

    double SinceRelease() const {
        return sinceRelease_;
    }

    bool Covered() const {
        return covered_;
    }

    double GrenadeMiss() const {
        return grenadeMiss_;
    } // 구덩이 중심에서 떨어진 거리

    double SmokeMiss() const {
        return smokeMiss_;
    }

    Vec3 SmokeAt() const {
        return smokeAt_;
    }

    double SmokeAge() const {
        return smokeAge_;
    }

    Vec3 BlastAt() const {
        return blastAt_;
    }

    int Score() const;
    Controls Autopilot() const;

private:
    void Launch(bool smoke);

    void Enter(Phase p) {
        phase_ = p, time_ = 0;
    }

    Phase phase_ = Phase::Brief;
    double time_ = 0, power_ = 0, aim_ = 0, fuse_ = Fuse, sinceRelease_ = 0, grenadeMiss_ = 99,
           smokeMiss_ = 99, smokeAge_ = 0;
    Vec3 pos_{}, vel_{}, smokeAt_{}, blastAt_{};
    bool pinOut_ = false, released_ = false, covered_ = false, coverLate_ = false;
    int bounces_ = 0;
};

// ------------------------------------------------------------------ 전체 진행
struct StageResult {
    int score = 0;
    std::string detail;
};

class Game {
public:
    explicit Game(uint32_t seed);
    void Step(const Controls& c, double dt);
    void Begin(Stage stage); // 캡처·연습용으로 바로 그 단계부터

    Stage GetStage() const {
        return stage_;
    }

    double StageTime() const {
        return stageTime_;
    }

    bool Intermission() const {
        return intermission_ >= 0;
    } // 단계 사이 결과 카드

    double IntermissionTime() const {
        return intermission_;
    }

    std::vector<Cue> TakeCues();

    const std::string& Message() const {
        return message_;
    }

    double MessageTime() const {
        return messageTime_;
    }

    const EntryDrill& Entry() const {
        return entry_;
    }

    const Runner& Player() const {
        return player_;
    }

    const std::array<Runner, 3>& Rivals() const {
        return rivals_;
    }

    const Boat& GetBoat() const {
        return boat_;
    }

    const Range& GetRange() const {
        return range_;
    }

    const Throwing& GetThrowing() const {
        return throwing_;
    }

    const std::array<StageResult, ScoredStages>& Results() const {
        return results_;
    }

    int Total() const;              // 0..100 평균
    std::string_view Grade() const; // 특급·1급·2급·3급

    int Best() const {
        return best_;
    }

    void SetBest(int best) {
        best_ = best;
    }

    Controls Autopilot(double dt);

private:
    void Finish(int index, int score, std::string detail);
    void Advance();
    std::mt19937 rng_;
    Stage stage_ = Stage::Title;
    double stageTime_ = 0, intermission_ = -1, messageTime_ = 9;
    std::vector<Cue> cues_;
    std::string message_, lastMessage_;
    EntryDrill entry_;
    Runner player_;
    std::array<Runner, 3> rivals_;
    Boat boat_;
    Range range_;
    Throwing throwing_;
    std::array<StageResult, ScoredStages> results_{};
    int best_ = 0;
};
} // namespace BootCamp
