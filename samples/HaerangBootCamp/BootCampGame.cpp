#include "BootCampGame.hpp"

#include <cmath>
#include <format>
#include <numbers>

namespace BootCamp {
namespace {
constexpr double Pi = std::numbers::pi;

double Clamp01(double v) {
    return std::clamp(v, 0., 1.);
}

int ClampScore(double v) {
    return int(std::lround(std::clamp(v, 0., 100.)));
}

double Uniform(std::mt19937& rng, double a, double b) {
    return std::uniform_real_distribution<double>(a, b)(rng);
}

double Length(Vec3 v) {
    return std::sqrt(v.Dot(v));
}

double Flat(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}
} // namespace

std::string_view StageName(Stage stage) {
    switch (stage) {
    case Stage::Title:
        return "훈련소 정문";
    case Stage::Entry:
        return "입소식";
    case Stage::Course:
        return "유격 장애물 코스";
    case Stage::Boat:
        return "IBS 고무보트 상륙";
    case Stage::Range:
        return "K2 소총 사격";
    case Stage::Grenade:
        return "수류탄·연막탄 투척";
    case Stage::Graduation:
        return "수료식";
    }
    return "";
}

// =================================================================== 입소식
void EntryDrill::Reset(std::mt19937& rng) {
    *this = {};
    const std::array base{2.6, 1.9, 2.1, 1.7};
    for (int i = 0; i < Orders; ++i)
        delays_[size_t(i)] = base[size_t(i)] + Uniform(rng, 0, .9);
    wait_ = delays_[0];
}

void EntryDrill::Step(const Controls& c, double dt, std::vector<Cue>& cues, std::string& message) {
    if (done_)
        return;
    if (index_ >= Orders) {
        after_ += dt;
        done_ = after_ > 1.8;
        return;
    }
    if (!called_) {
        wait_ -= dt;
        if (c.action) {
            ++mistakes_;
            cues.push_back(Cue::Bad);
            message = "동작 그만! 구령 전에 움직이지 마라!";
        }
        if (wait_ <= 0) {
            called_ = true;
            sinceCall_ = 0;
            cues.push_back(index_ == 0 ? Cue::Whistle : Cue::Command);
            constexpr std::array orders{"차렷!", "교관님께 경례!", "바로!",
                                        "해병대 훈련병! 함성 발사!"};
            message = orders[size_t(index_)];
        }
        return;
    }
    sinceCall_ += dt;
    const bool late = sinceCall_ > 2.5;
    if (c.action || late) {
        const double r = late ? 2.5 : sinceCall_;
        reactions_[size_t(index_)] = r;
        constexpr std::array postures{1, 2, 1, 3};
        posture_ = postures[size_t(index_)];
        cues.push_back(r < .8 ? Cue::Good : Cue::Bad);
        if (index_ == Orders - 1)
            cues.push_back(Cue::Cheer);
        message = late     ? "늦었다! 다시는 늦지 마라!"
                  : r < .4 ? std::format("칼각! {:.2f}초", r)
                  : r < .8 ? std::format("좋아. {:.2f}초", r)
                           : std::format("느리다! {:.2f}초", r);
        ++index_;
        called_ = false;
        if (index_ < Orders)
            wait_ = delays_[size_t(index_)];
    }
}

int EntryDrill::Score() const {
    double sum = 0;
    for (const double r : reactions_)
        sum += std::clamp(100 - (r - .3) / 1.2 * 70, 25., 100.);
    return ClampScore(sum / Orders - mistakes_ * 8);
}

// =================================================================== 유격 장애물
const std::vector<CourseSection>& CourseLayout() {
    static const std::vector<CourseSection> layout{
        {Obstacle::Tires, 14, 9}, {Obstacle::Wall, 34, 1}, {Obstacle::Wire, 50, 12},
        {Obstacle::Beam, 76, 6},  {Obstacle::Rope, 98, 1}, {Obstacle::Finish, CourseLength, 0},
    };
    return layout;
}

namespace {
constexpr double TireRows[]{15.5, 18.5, 21.5};
constexpr double RunSpeed = 6.2, CrawlSpeed = 1.8, BeamSpeed = 2.0, RopeTop = 3.6;
} // namespace

void Runner::Reset(double skill) {
    *this = {};
    skill_ = skill;
}

const CourseSection* Runner::Section() const {
    for (const auto& s : CourseLayout())
        if (s_ >= s.start && s_ <= s.start + s.length)
            return &s;
    return nullptr;
}

const CourseSection* Runner::Next() const {
    for (const auto& s : CourseLayout())
        if (s.start + s.length >= s_)
            return &s;
    return nullptr;
}

void Runner::Enter(Mode mode) {
    mode_ = mode;
    modeTime_ = 0;
}

void Runner::Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>* cues,
                  std::string* message) {
    const auto cue = [&](Cue q) {
        if (cues)
            cues->push_back(q);
    };
    const auto say = [&](std::string_view text) {
        if (message)
            *message = text;
    };
    modeTime_ += dt;
    if (mode_ == Mode::Done)
        return;
    elapsed_ += dt;
    const double top = RunSpeed * (.72 + .28 * skill_);
    const auto& layout = CourseLayout();
    const auto& wall = layout[1];
    const auto& wire = layout[2];
    const auto& beam = layout[3];
    const auto& rope = layout[4];
    const double wallAt = wall.start + .5, ropeAt = rope.start + .5;

    switch (mode_) {
    case Mode::Run:
    case Mode::Air: {
        speed_ = c.forward ? std::min(top, speed_ + 9 * dt) : std::max(0., speed_ - 12 * dt);
        if (mode_ == Mode::Run && c.action && s_ < wallAt - .5 && s_ > wallAt - 2.6) {
            wallReady_ = true; // 벽 앞에서 미리 누르면 멈추지 않고 넘는다
        } else if (mode_ == Mode::Run && c.action) {
            vy_ = 4.3;
            Enter(Mode::Air);
            cue(Cue::Jump);
        }
        if (c.crouch && s_ > wire.start - 4 && s_ < wire.start + wire.length) {
            Enter(Mode::Crawl);
            cue(Cue::Crawl);
            speed_ = std::min(speed_, CrawlSpeed);
            break;
        }
        const double before = s_;
        s_ += speed_ * dt;
        if (mode_ == Mode::Air) {
            vy_ -= 13 * dt;
            y_ += vy_ * dt;
            if (y_ <= 0) {
                y_ = 0;
                Enter(Mode::Run);
                cue(Cue::Land);
            }
        }
        if (int(s_ / 1.45) != lastStep_ && mode_ == Mode::Run && speed_ > .5) {
            lastStep_ = int(s_ / 1.45);
            cue(Cue::Step);
        }
        // 타이어 줄: 땅에 붙어 지나가면 걸려 넘어진다
        for (const double row : TireRows)
            if (before < row && s_ >= row && y_ < .18) {
                ++penalties_;
                speed_ = 0;
                Enter(Mode::Stumble);
                resume_ = .9;
                cue(Cue::Thud);
                say("타이어에 걸렸다! 스페이스로 뛰어 넘어라!");
                return;
            }
        // 판자벽
        if (before < wallAt - .45 && s_ >= wallAt - .45) {
            s_ = wallAt - .45;
            y_ = 0;
            if (wallReady_) {
                Enter(Mode::Climb);
                cue(Cue::Climb);
            } else {
                ++penalties_;
                speed_ = 0;
                Enter(Mode::Stumble);
                resume_ = .7;
                cue(Cue::Thud);
                say("쾅! 벽 앞에서 스페이스!");
            }
            return;
        }
        if (s_ >= wallAt - .45 && s_ < wallAt && mode_ == Mode::Run) {
            s_ = wallAt - .45;
            speed_ = 0;
            if (c.action) {
                Enter(Mode::Climb);
                cue(Cue::Climb);
            }
            return;
        }
        // 철조망: 서서 들어가면 걸린다
        if (before < wire.start && s_ >= wire.start) {
            s_ = wire.start;
            ++penalties_;
            speed_ = 0;
            y_ = 0;
            Enter(Mode::Stumble);
            resume_ = 1.1;
            cue(Cue::Thud);
            say("철조망에 걸렸다! C로 낮은 포복!");
            return;
        }
        // 평균대
        if (before < beam.start && s_ >= beam.start) {
            Enter(Mode::Beam);
            y_ = .9;
            balance_ = 0, balanceVel_ = 0;
            speed_ = std::min(speed_, BeamSpeed);
            cue(Cue::Land);
            return;
        }
        // 밧줄
        if (before < ropeAt - .4 && s_ >= ropeAt - .4) {
            s_ = ropeAt - .4;
            speed_ = 0;
            y_ = 0;
            rope_ = 0;
            lastRopeHand_ = 0;
            Enter(Mode::Rope);
            cue(Cue::RopeGrab);
            say("A, D 번갈아 눌러 밧줄 오르기!");
            return;
        }
        if (s_ >= CourseLength) {
            s_ = CourseLength;
            Enter(Mode::Done);
            cue(Cue::Bell);
            say(std::format("완주! {:.1f}초", elapsed_));
        }
        break;
    }
    case Mode::Climb: {
        constexpr double Duration = 1.45;
        const double k = Clamp01(modeTime_ / Duration);
        s_ = wallAt - .45 + 1.1 * Clamp01((k - .45) / .55);
        y_ = 2.05 * std::sin(Pi * std::min(1., k * 1.15)) * (k < .55 ? Clamp01(k / .45) : 1);
        if (k >= 1) {
            y_ = 0;
            wallReady_ = false;
            speed_ = 2.6;
            Enter(Mode::Run);
            cue(Cue::Land);
        }
        break;
    }
    case Mode::Crawl: {
        speed_ = c.forward ? CrawlSpeed * (.7 + .3 * skill_) : 0;
        s_ += speed_ * dt;
        if (speed_ > 0 && int(s_ / .8) != lastStep_) {
            lastStep_ = int(s_ / .8);
            cue(Cue::Crawl);
        }
        if (s_ > wire.start + wire.length + .3) {
            Enter(Mode::Run);
            speed_ = 1.5;
            say("일어나 뛰어!");
        }
        break;
    }
    case Mode::Beam: {
        speed_ = c.forward ? BeamSpeed * (.75 + .25 * skill_) : 0;
        s_ += speed_ * dt;
        // 흔들림: 기울수록 더 기운다(불안정), A/D로 반대로 버틴다
        const double gust = std::normal_distribution<double>(0, 3.2)(rng);
        balanceVel_ += (balance_ * 2.3 + gust * .55 - c.steer * 4.2) * dt;
        balanceVel_ *= std::exp(-1.1 * dt);
        balance_ += balanceVel_ * dt;
        lean_ = balance_ * .38;
        if (std::abs(balance_) > .55 && std::fmod(modeTime_, .5) < dt)
            cue(Cue::Wobble);
        if (std::abs(balance_) > 1) {
            ++penalties_;
            Enter(Mode::Fallen);
            cue(Cue::Fall);
            say("떨어졌다! 처음부터 다시!");
            break;
        }
        if (s_ >= beam.start + beam.length) {
            y_ = 0;
            lean_ = 0;
            Enter(Mode::Run);
            speed_ = 2.5;
            cue(Cue::Land);
        }
        break;
    }
    case Mode::Fallen: {
        const double k = Clamp01(modeTime_ / 1.6);
        y_ = std::max(0., .9 - 1.6 * k * k * 4);
        lean_ = (balance_ > 0 ? 1 : -1) * std::min(1.4, k * 4);
        if (k >= 1) {
            s_ = beam.start - 1.6;
            y_ = 0, lean_ = 0, speed_ = 0, balance_ = 0, balanceVel_ = 0;
            Enter(Mode::Run);
        }
        break;
    }
    case Mode::Rope: {
        if (rope_ < RopeTop) {
            const int hand = c.left ? -1 : c.right ? 1 : 0;
            if (hand && hand != lastRopeHand_) {
                rope_ += .36;
                lastRopeHand_ = hand;
                cue(Cue::Climb);
            } else if (hand) {
                rope_ = std::max(0., rope_ - .05);
            }
            rope_ = std::max(0., rope_ - .12 * dt);
            y_ = rope_;
            if (rope_ >= RopeTop) {
                rope_ = RopeTop;
                modeTime_ = 0;
                cue(Cue::Bell);
                say("땡! 종 쳤다! 내려가!");
            }
        } else {
            y_ = RopeTop * (1 - Clamp01(modeTime_ / .9));
            if (modeTime_ > .9) {
                y_ = 0;
                s_ = ropeAt + .5;
                speed_ = 2;
                Enter(Mode::Run);
                cue(Cue::Land);
            }
        }
        break;
    }
    case Mode::Stumble:
        y_ = 0;
        if (modeTime_ >= resume_) {
            const bool inWire = s_ >= wire.start - .1 && s_ < wire.start + wire.length;
            Enter(inWire ? Mode::Crawl : Mode::Run);
        }
        break;
    case Mode::Done:
        break;
    }
}

Controls Runner::Autopilot(std::mt19937& rng, double dt) {
    Controls c;
    c.forward = true;
    const auto& layout = CourseLayout();
    const double wallAt = layout[1].start + .5;
    const auto& wire = layout[2];
    // 실수: 기술이 낮을수록 반응이 늦다
    const double slack = (1 - skill_) * .9;
    switch (mode_) {
    case Mode::Run:
        for (const double row : TireRows)
            if (row - s_ > 0 && row - s_ < .9 + .3 * skill_ - slack * Uniform(rng, 0, 1))
                c.action = true;
        if (s_ > wallAt - 2.2 && s_ < wallAt - .5 && !wallReady_)
            c.action = Uniform(rng, 0, 1) < .2 + .8 * skill_;
        if (s_ >= wallAt - .46 && s_ < wallAt)
            c.action = true;
        if (s_ > wire.start - 2.5 && s_ < wire.start)
            c.crouch = Uniform(rng, 0, 1) < .1 + .9 * skill_;
        break;
    case Mode::Beam:
        c.steer =
            std::clamp(balance_ * 1.6 + balanceVel_ * .7 + Uniform(rng, -.3, .3) * slack, -1., 1.);
        break;
    case Mode::Rope:
        autoTimer_ -= dt;
        if (autoTimer_ <= 0) {
            autoTimer_ = .14 + .18 * (1 - skill_) + Uniform(rng, 0, .05);
            autoHand_ = -autoHand_;
            (autoHand_ < 0 ? c.left : c.right) = true;
        }
        break;
    default:
        break;
    }
    return c;
}

// =================================================================== IBS 상륙
void Boat::Reset() {
    *this = {};
}

void Boat::Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>& cues,
                std::string& message) {
    if (landed_) {
        landTime_ += dt;
        speed_ = std::max(0., speed_ - 3 * dt);
        return;
    }
    elapsed_ += dt;
    gradeTime_ += dt;
    beatPhase_ += dt / Beat;
    if (beatPhase_ >= 1) {
        beatPhase_ -= 1;
        ++beats_;
        count_ = count_ == 1 ? 2 : 1;
        cues.push_back(Cue::Beat);
    }
    const int nearest = beats_ + (beatPhase_ > .5 ? 1 : 0);
    if (c.action) {
        const double error = std::min(beatPhase_, 1 - beatPhase_) * Beat;
        if (nearest == lastBeatPressed_) {
            grade_ = "노 엉킴!";
            thrust_ = -.2;
        } else if (error < .09) {
            grade_ = "완벽!";
            ++perfect_;
            thrust_ = 1;
            cues.push_back(Cue::Perfect);
        } else if (error < .2) {
            grade_ = "좋아";
            thrust_ = .65;
        } else {
            grade_ = "엇박!";
            thrust_ = .22;
        }
        lastBeatPressed_ = nearest;
        ++strokes_;
        strokePhase_ = 0;
        gradeTime_ = 0;
        speed_ = std::max(0., speed_ + thrust_ * 1.05);
        cues.push_back(Cue::Stroke);
    }
    strokePhase_ = std::min(1., strokePhase_ + dt / .62);
    speed_ += .55 * dt; // 동기들도 젓는다
    speed_ -= speed_ * .3 * dt;
    speed_ = std::clamp(speed_, 0., 5.2);

    // 조류에 뱃머리가 돌아가고 A/D로 바로 잡는다
    drift_ += std::normal_distribution<double>(0, .35)(rng) * dt;
    drift_ = std::clamp(drift_ * std::exp(-.3 * dt), -.22, .22);
    heading_ += (drift_ + c.steer * .75) * dt;
    heading_ = std::clamp(heading_, -.9, .9);
    distance_ -= speed_ * std::cos(heading_) * dt;

    rollVel_ += (-roll_ * 6 - rollVel_ * 1.6) * dt;
    roll_ += rollVel_ * dt;

    waveEta_ -= dt;
    if (waveEta_ <= 0) {
        if (std::abs(heading_ - waveAngle_) > .3) {
            ++broaches_;
            speed_ *= .35;
            rollVel_ += (heading_ > waveAngle_ ? 1 : -1) * 2.2;
            cues.push_back(Cue::Broach);
            message = "파도에 옆구리를 맞았다! 뱃머리를 파도 쪽으로!";
        } else {
            speed_ *= .88;
            rollVel_ += .5;
            cues.push_back(Cue::Wave);
            message = "파도 돌파!";
        }
        waveEta_ = Uniform(rng, 5.5, 8.5);
        waveAngle_ = Uniform(rng, -.45, .45);
    }
    if (distance_ <= 0) {
        distance_ = 0;
        landed_ = true;
        cues.push_back(Cue::Beach);
        message = std::format("상륙 성공! {:.1f}초", elapsed_);
    }
}

int Boat::Score() const {
    const double time = 100 - std::max(0., elapsed_ - 46) * 1.6;
    const double rhythm = strokes_ ? 100. * perfect_ / strokes_ : 0;
    return ClampScore(.6 * time + .4 * rhythm + 8 - broaches_ * 9);
}

Controls Boat::Autopilot() const {
    Controls c;
    const int nearest = beats_ + (beatPhase_ > .5 ? 1 : 0);
    c.action = (beatPhase_ > .965 || beatPhase_ < .035) && nearest != lastBeatPressed_;
    const double target = waveEta_ < 3.2 ? waveAngle_ : 0;
    c.steer = std::clamp((target - heading_) * 4, -1., 1.);
    return c;
}

// =================================================================== K2 사격
void Range::Reset(std::mt19937&) {
    *this = {};
    const std::array<std::pair<double, double>, Targets> layout{{{25, -1.2},
                                                                 {25, 1.0},
                                                                 {50, .3},
                                                                 {50, -2.0},
                                                                 {100, 1.5},
                                                                 {25, 2.2},
                                                                 {50, -.8},
                                                                 {100, -1.8},
                                                                 {100, .2},
                                                                 {50, 1.8}}};
    for (size_t i = 0; i < targets_.size(); ++i) {
        targets_[i].distance = layout[i].first;
        targets_[i].x = layout[i].second;
        targets_[i].window = layout[i].first < 30 ? 4.2 : layout[i].first < 60 ? 5 : 6;
    }
}

Vec3 Range::AimPoint(double yaw, double pitch, double distance) {
    const Vec3 dir{std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                   -std::cos(yaw) * std::cos(pitch)};
    const double t = distance / std::max(1e-6, -dir.z);
    return Vec3{0, EyeHeight, 0} + dir * t;
}

void Range::Step(const Controls& c, double dt, std::mt19937& rng, std::vector<Cue>& cues,
                 std::string& message) {
    if (done_)
        return;
    yaw_ = std::clamp(yaw_ + c.lookX, -.32, .32);
    pitch_ = std::clamp(pitch_ + c.lookY, -.12, .16);

    // 숨: 참으면 흔들림이 1/4, 오래 참으면 오히려 떨린다
    const bool wantHold = c.steady && breath_ > 0;
    holding_ = wantHold;
    breath_ = wantHold ? std::max(0., breath_ - dt / 4) : std::min(1., breath_ + dt / 3);
    const double out = breath_ < .02 && c.steady ? 1.7 : 1;
    const double amp = .0105 * (holding_ ? .22 : 1) * out;
    swayTime_ += dt;
    const double t = swayTime_;
    swayX_ = amp * (std::sin(1.3 * t) + .5 * std::sin(2.9 * t + 1));
    swayY_ = amp * .8 * (std::sin(1.7 * t + .5) + .4 * std::sin(3.7 * t));
    kickX_ *= std::exp(-8 * dt);
    kickY_ *= std::exp(-8 * dt);
    kick_ *= std::exp(-11 * dt);
    sinceShot_ += dt;

    // 표적 순서대로 세우기
    intro_ -= dt;
    for (auto& target : targets_) {
        if (!target.active)
            continue;
        target.clock += dt;
        const bool standing = !target.hit && target.clock < target.window;
        target.up = std::clamp(target.up + (standing ? dt / .35 : -dt / .25), 0., 1.);
        if (!standing && target.up <= 0) {
            target.active = false;
            target.done = true;
            if (!target.hit)
                message = "표적이 내려갔다… 다음!";
        }
    }
    const bool busy = current_ >= 0 && !targets_[size_t(current_)].done;
    if (intro_ <= 0 && !busy) {
        gap_ -= dt;
        if (gap_ <= 0 && next_ < Targets) {
            current_ = next_++;
            targets_[size_t(current_)].active = true;
            targets_[size_t(current_)].clock = 0;
            cues.push_back(Cue::TargetUp);
            gap_ = .9;
        } else if (next_ >= Targets && gap_ < -1.2) {
            done_ = true;
        }
    }

    if (c.action && intro_ <= 0) {
        if (ammo_ <= 0) {
            cues.push_back(Cue::Click);
            message = "탄 없음!";
            return;
        }
        if (sinceShot_ < .15)
            return;
        --ammo_;
        sinceShot_ = 0;
        cues.push_back(Cue::Shot);
        lastHit_ = false;
        const double shotYaw = Yaw(), shotPitch = Pitch();
        kickY_ += .017;
        kickX_ += Uniform(rng, -.006, .006);
        kick_ = 1;
        double far = 130;
        if (current_ >= 0) {
            auto& target = targets_[size_t(current_)];
            const Vec3 p = AimPoint(shotYaw, shotPitch, target.distance);
            far = target.distance;
            const double dx = p.x - target.x, dy = p.y - BoardCenter;
            // 실루엣: 머리(원) + 어깨 아래 몸통
            const bool head = std::hypot(dx, dy - .28) < .1;
            const bool body = std::abs(dx) < .235 && dy > -BoardHeight / 2 && dy < .16;
            if (target.up > .7 && (head || body)) {
                const double r = std::hypot(dx, dy + .05);
                target.ring = r < .06 ? 10 : r < .12 ? 9 : r < .18 ? 8 : 7;
                target.hit = true;
                ++hits_;
                points_ += target.ring;
                lastHit_ = true;
                impact_ = {p.x, p.y, -target.distance};
                cues.push_back(target.ring >= 10 ? Cue::Bullseye : Cue::Hit);
                message = target.ring >= 10 ? "명중! 정중앙 10점!"
                                            : std::format("명중! {}점", target.ring);
                return;
            }
        }
        // 빗나감: 표적 뒤 흙 둔덕(거리 + 8m)에 흙먼지
        const Vec3 p = AimPoint(shotYaw, shotPitch, far + 8);
        impact_ = {p.x, std::max(0., p.y), -(far + 8)};
        cues.push_back(Cue::Miss);
    }
}

int Range::Score() const {
    return ClampScore(points_);
}

Controls Range::Autopilot() const {
    Controls c;
    if (current_ < 0)
        return c;
    const auto& target = targets_[size_t(current_)];
    const double wantYaw = std::atan2(target.x, target.distance);
    const double wantPitch = std::atan2(BoardCenter - .05 - EyeHeight, target.distance);
    c.lookX = (wantYaw - yaw_) * .2;
    c.lookY = (wantPitch - pitch_) * .2;
    c.steady = breath_ > .25 && target.up > .5;
    const double ex = std::abs(Yaw() - wantYaw) * target.distance,
                 ey = std::abs(Pitch() - wantPitch) * target.distance;
    c.action = target.up > .9 && !target.hit && ex < .07 && ey < .07 && sinceShot_ > .5;
    return c;
}

// =================================================================== 투척
void Throwing::Reset() {
    *this = {};
}

void Throwing::Launch(bool smoke) {
    const double elevation = smoke ? .5 : .72;
    const double speed = smoke ? 5 + 10 * power_ : 8 + 12 * power_;
    const Vec3 horizontal{std::sin(aim_), 0, -std::cos(aim_)};
    pos_ = Vec3{.3, 1.55, -.3};
    vel_ = horizontal * (std::cos(elevation) * speed) + Vec3{0, std::sin(elevation) * speed, 0};
    released_ = true;
    sinceRelease_ = 0;
    fuse_ = Fuse;
    bounces_ = 0;
}

void Throwing::Step(const Controls& c, double dt, std::vector<Cue>& cues, std::string& message) {
    time_ += dt;
    const auto charge = [&](bool smoke) {
        aim_ = std::clamp(aim_ + c.steer * .9 * dt + c.lookX, -.6, .6);
        if (c.actionDown || c.action) {
            // 0→1→0… 왕복 게이지: 원하는 힘에서 떼야 한다
            const double cycle = std::fmod(time_, 2.2) / 1.1;
            power_ = cycle < 1 ? cycle : 2 - cycle;
        } else if (c.actionUp && power_ > .02) {
            Launch(smoke);
            cues.push_back(Cue::Throw);
            cues.push_back(Cue::Spoon);
            message = smoke ? "연막탄 투척!" : "수류탄! 엎드려!";
            Enter(smoke ? Phase::SmokeFlight : Phase::Flight);
        } else {
            time_ = 0; // 누르기 전에는 게이지가 0에서 기다린다
            power_ = 0;
        }
    };
    const auto fly = [&] {
        sinceRelease_ += dt;
        vel_.y -= 9.8 * dt;
        pos_ += vel_ * dt;
        if (pos_.y < .05) {
            pos_.y = .05;
            if (std::abs(vel_.y) > 1.2) {
                cues.push_back(Cue::Bounce);
                ++bounces_;
            }
            vel_ = Vec3{vel_.x * .55, -vel_.y * .25, vel_.z * .55};
            if (std::abs(vel_.y) < .4)
                vel_.y = 0;
        }
    };
    switch (phase_) {
    case Phase::Brief:
        if (time_ > 2.4) {
            Enter(Phase::Pin);
            message = "안전핀 뽑아! (E)";
            cues.push_back(Cue::Command);
        }
        break;
    case Phase::Pin:
    case Phase::SmokeBrief:
        if (c.pin || (phase_ == Phase::Pin && c.action && time_ > .3)) {
            pinOut_ = true;
            cues.push_back(Cue::Pin);
            message = phase_ == Phase::Pin ? "던져! 꾹 눌러 힘 조절, 떼서 투척"
                                           : "연막탄 던져! 깃발 쪽으로";
            Enter(phase_ == Phase::Pin ? Phase::Charge : Phase::SmokeCharge);
            power_ = 0;
        }
        break;
    case Phase::Charge:
        charge(false);
        break;
    case Phase::SmokeCharge:
        charge(true);
        break;
    case Phase::Flight:
    case Phase::Cover: {
        fly();
        fuse_ -= dt;
        if (c.crouch && !covered_) {
            covered_ = true;
            coverLate_ = sinceRelease_ > 1.8;
            cues.push_back(Cue::Cover);
        }
        if (phase_ == Phase::Flight && sinceRelease_ > .5) {
            Enter(Phase::Cover);
            if (!covered_)
                message = "엎드려!! (C)";
        }
        if (fuse_ <= 0) {
            blastAt_ = pos_;
            grenadeMiss_ = Flat(pos_, PitCenter());
            cues.push_back(Cue::Explosion);
            message = Flat(pos_, {}) < 9   ? "너무 가깝다! 위험!"
                      : grenadeMiss_ < 2.5 ? std::format("구덩이 명중! 오차 {:.1f}m", grenadeMiss_)
                                           : std::format("폭발! 목표에서 {:.1f}m", grenadeMiss_);
            Enter(Phase::Blast);
        }
        break;
    }
    case Phase::Blast:
        if (time_ > 3.2) {
            Enter(Phase::SmokeBrief);
            pinOut_ = released_ = false;
            aim_ = 0;
            message = "연막탄 준비! 안전핀 뽑아! (E)";
            cues.push_back(Cue::Command);
        }
        break;
    case Phase::SmokeFlight: {
        fly();
        const double speed = Length(vel_);
        if (sinceRelease_ > 1.1 && smokeAge_ == 0) {
            smokeAge_ = 1e-6;
            cues.push_back(Cue::Smoke);
        }
        if (smokeAge_ > 0)
            smokeAge_ += dt;
        smokeAt_ = pos_;
        if (pos_.y <= .06 && speed < .35 && sinceRelease_ > .6) {
            vel_ = {};
            smokeMiss_ = Flat(pos_, SmokeMark());
            message = smokeMiss_ < 2 ? std::format("표시 지점 연막 완벽! {:.1f}m", smokeMiss_)
                                     : std::format("연막 차장. 표시에서 {:.1f}m", smokeMiss_);
            if (smokeAge_ == 0) {
                smokeAge_ = 1e-6;
                cues.push_back(Cue::Smoke);
            }
            Enter(Phase::Smoke);
        }
        break;
    }
    case Phase::Smoke:
        smokeAge_ += dt;
        if (time_ > 6)
            Enter(Phase::Done);
        break;
    case Phase::Done:
        smokeAge_ += dt;
        break;
    }
}

int Throwing::Score() const {
    double g = 100 - grenadeMiss_ * 7;
    if (!covered_)
        g -= 25;
    else if (coverLate_)
        g -= 10;
    if (Flat(blastAt_, {}) < 9)
        g = std::min(g, 20.);
    const double s = 100 - smokeMiss_ * 8;
    return ClampScore(.6 * std::clamp(g, 0., 100.) + .4 * std::clamp(s, 0., 100.));
}

Controls Throwing::Autopilot() const {
    Controls c;
    const bool smoke = phase_ == Phase::SmokeCharge;
    switch (phase_) {
    case Phase::Pin:
    case Phase::SmokeBrief:
        c.pin = time_ > .6;
        break;
    case Phase::Charge:
    case Phase::SmokeCharge: {
        const Vec3 goal = smoke ? SmokeMark() : PitCenter();
        const double want = std::atan2(goal.x, -goal.z);
        c.steer = std::clamp((want - aim_) * 6, -1., 1.);
        const double range = std::hypot(goal.x, goal.z);
        const double elevation = smoke ? .5 : .72;
        // 발사 높이 1.55m를 고려한 근사 초속
        const double speed = std::sqrt(
            9.8 * range * range /
            (2 * std::cos(elevation) * std::cos(elevation) * (range * std::tan(elevation) + 1.55)));
        const double ideal = smoke ? (speed - 5) / 10 * .82 : (speed - 8) / 12;
        const bool aimed = std::abs(want - aim_) < .02;
        if (aimed && (time_ < .05 || power_ < ideal - .012))
            c.actionDown = true;
        else if (aimed)
            c.actionUp = true;
        break;
    }
    case Phase::Flight:
    case Phase::Cover:
        c.crouch = sinceRelease_ > .7;
        break;
    default:
        break;
    }
    return c;
}

// =================================================================== 전체
Game::Game(uint32_t seed) : rng_(seed) {
    entry_.Reset(rng_);
}

std::vector<Cue> Game::TakeCues() {
    std::vector<Cue> out;
    out.swap(cues_);
    return out;
}

void Game::Begin(Stage stage) {
    stage_ = stage;
    stageTime_ = 0;
    intermission_ = -1;
    std::string msg;
    switch (stage) {
    case Stage::Entry:
        entry_.Reset(rng_);
        msg = "입소식. 교관 구령에 맞춰 스페이스!";
        break;
    case Stage::Course: {
        player_.Reset(1);
        const std::array skills{.78, .9, .66};
        for (size_t i = 0; i < rivals_.size(); ++i)
            rivals_[i].Reset(skills[i]);
        msg = "유격 코스! W 달리기 · 스페이스 점프/벽 · C 포복";
        break;
    }
    case Stage::Boat:
        boat_.Reset();
        msg = "IBS 상륙! \"하나, 둘\" 박자에 스페이스로 노 젓기";
        break;
    case Stage::Range:
        range_.Reset(rng_);
        msg = "사격 준비! 마우스 조준 · 우클릭/Shift 숨 참기 · 클릭 사격";
        break;
    case Stage::Grenade:
        throwing_.Reset();
        msg = "수류탄 교장. 교관 지시를 따른다";
        break;
    case Stage::Graduation:
        msg = "해병대 수료식";
        cues_.push_back(Cue::Fanfare);
        break;
    case Stage::Title:
        break;
    }
    if (!msg.empty()) {
        message_ = msg;
        messageTime_ = 0;
    }
    if (stage != Stage::Title && stage != Stage::Graduation)
        cues_.push_back(Cue::Whistle);
}

void Game::Finish(int index, int score, std::string detail) {
    results_[size_t(index)] = {score, std::move(detail)};
    intermission_ = 0;
    cues_.push_back(Cue::Fanfare);
    if (index == ScoredStages - 1)
        best_ = std::max(best_, Total());
}

void Game::Advance() {
    switch (stage_) {
    case Stage::Entry:
        Begin(Stage::Course);
        break;
    case Stage::Course:
        Begin(Stage::Boat);
        break;
    case Stage::Boat:
        Begin(Stage::Range);
        break;
    case Stage::Range:
        Begin(Stage::Grenade);
        break;
    case Stage::Grenade:
        Begin(Stage::Graduation);
        break;
    default:
        Begin(Stage::Title);
        break;
    }
}

void Game::Step(const Controls& c, double dt) {
    stageTime_ += dt;
    messageTime_ += dt;
    std::string msg;
    if (intermission_ >= 0) {
        intermission_ += dt;
        if ((c.action && intermission_ > 1.2) || intermission_ > 9) {
            cues_.push_back(Cue::Click);
            Advance();
        }
        return;
    }
    switch (stage_) {
    case Stage::Title:
        if (c.action) {
            cues_.push_back(Cue::Click);
            results_ = {};
            Begin(Stage::Entry);
        }
        break;
    case Stage::Entry:
        entry_.Step(c, dt, cues_, msg);
        if (entry_.Done())
            Finish(0, entry_.Score(),
                   std::format("반응 평균 {:.2f}초 · 실수 {}회",
                               (entry_.Reactions()[0] + entry_.Reactions()[1] +
                                entry_.Reactions()[2] + entry_.Reactions()[3]) /
                                   4,
                               entry_.Mistakes()));
        break;
    case Stage::Course: {
        player_.Step(c, dt, rng_, &cues_, &msg);
        for (auto& rival : rivals_)
            rival.Step(rival.Autopilot(rng_, dt), dt, rng_, nullptr, nullptr);
        if (player_.GetMode() == Runner::Mode::Done && player_.ModeTime() > 1.5) {
            int place = 1;
            for (const auto& r : rivals_)
                place += r.GetMode() == Runner::Mode::Done && r.Elapsed() < player_.Elapsed();
            const int score =
                ClampScore(100 - std::max(0., player_.Elapsed() - 37) * 2.4 + (place == 1 ? 5 : 0));
            Finish(1, score,
                   std::format("{:.1f}초 · {}등 · 실수 {}회", player_.Elapsed(), place,
                               player_.Penalties()));
        }
        break;
    }
    case Stage::Boat:
        boat_.Step(c, dt, rng_, cues_, msg);
        if (boat_.Landed() && boat_.LandTime() > 3)
            Finish(2, boat_.Score(),
                   std::format("{:.1f}초 · 완벽 {}/{} · 파도 맞음 {}", boat_.Elapsed(),
                               boat_.Perfects(), boat_.Strokes(), boat_.Broaches()));
        break;
    case Stage::Range:
        range_.Step(c, dt, rng_, cues_, msg);
        if (range_.Done())
            Finish(3, range_.Score(),
                   std::format("명중 {}/{} · {}점 · {}", range_.Hits(), Range::Targets,
                               range_.Points(), range_.Hits() >= 6 ? "합격" : "불합격"));
        break;
    case Stage::Grenade:
        throwing_.Step(c, dt, cues_, msg);
        if (throwing_.GetPhase() == Throwing::Phase::Done)
            Finish(4, throwing_.Score(),
                   std::format("수류탄 오차 {:.1f}m · 연막 오차 {:.1f}m{}", throwing_.GrenadeMiss(),
                               throwing_.SmokeMiss(),
                               throwing_.Covered() ? "" : " · 엎드려 안 함"));
        break;
    case Stage::Graduation:
        if (c.action && stageTime_ > 6) {
            cues_.push_back(Cue::Click);
            Begin(Stage::Title);
        }
        break;
    }
    if (!msg.empty()) {
        message_ = msg;
        messageTime_ = 0;
    }
}

int Game::Total() const {
    int sum = 0;
    for (const auto& r : results_)
        sum += r.score;
    return int(std::lround(sum / double(ScoredStages)));
}

std::string_view Game::Grade() const {
    const int t = Total();
    return t >= 90 ? "특급전사" : t >= 75 ? "1급 전사" : t >= 60 ? "2급 전사" : "3급 전사";
}

Controls Game::Autopilot(double dt) {
    Controls c;
    if (intermission_ >= 0) {
        c.action = intermission_ > 1.6;
        return c;
    }
    switch (stage_) {
    case Stage::Title:
        c.action = stageTime_ > .5;
        break;
    case Stage::Entry:
        c.action = !entry_.Waiting() && entry_.SinceCall() > .32;
        break;
    case Stage::Course:
        return player_.Autopilot(rng_, dt);
    case Stage::Boat:
        return boat_.Autopilot();
    case Stage::Range:
        return range_.Autopilot();
    case Stage::Grenade:
        return throwing_.Autopilot();
    case Stage::Graduation:
        break;
    }
    return c;
}
} // namespace BootCamp
