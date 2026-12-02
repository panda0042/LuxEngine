#include "../BootCampGame.hpp"

#include <cstdio>
#include <string>

using namespace BootCamp;

namespace {
int failures = 0;

void Check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

constexpr double Dt = 1. / 60;

// 자동 조종으로 한 단계를 끝까지 돈다.
int Play(Game& game, Stage stage, double limit) {
    game.Begin(stage);
    int steps = 0;
    while (!game.Intermission() && steps * Dt < limit) {
        game.Step(game.Autopilot(Dt), Dt);
        ++steps;
    }
    return steps;
}

void EntryReactionsAreScored() {
    std::mt19937 rng(3);
    EntryDrill drill;
    drill.Reset(rng);
    std::vector<Cue> cues;
    std::string msg;
    // 구령 전에 누르면 실수
    drill.Step({.action = true}, Dt, cues, msg);
    Check(drill.Mistakes() == 1, "입소식: 구령 전 동작은 실수");
    for (int i = 0; i < 60 * 30 && !drill.Done(); ++i) {
        Controls c;
        c.action = !drill.Waiting() && drill.SinceCall() > .3;
        drill.Step(c, Dt, cues, msg);
    }
    Check(drill.Done(), "입소식: 네 구령을 모두 마친다");
    Check(drill.Score() > 70 && drill.Score() < 100, "입소식: 빠른 반응은 높은 점수(실수 감점)");
}

void CourseNeedsEveryObstacleSkill() {
    std::mt19937 rng(5);
    // 달리기만 하면 타이어·벽·철조망에서 감점이 쌓이고 밧줄에서 멈춘다
    Runner lazy;
    lazy.Reset();
    for (int i = 0; i < 60 * 40; ++i)
        lazy.Step({.forward = true}, Dt, rng, nullptr, nullptr);
    Check(lazy.Penalties() >= 3, "유격: 기술 없이 달리면 걸려 넘어진다");
    Check(lazy.GetMode() != Runner::Mode::Done, "유격: 밧줄은 손을 번갈아야 오른다");

    Runner pro;
    pro.Reset(1);
    double maxRope = 0;
    for (int i = 0; i < 60 * 80 && pro.GetMode() != Runner::Mode::Done; ++i) {
        pro.Step(pro.Autopilot(rng, Dt), Dt, rng, nullptr, nullptr);
        if (pro.GetMode() == Runner::Mode::Rope)
            maxRope = std::max(maxRope, pro.RopeHeight());
    }
    Check(pro.GetMode() == Runner::Mode::Done, "유격: 자동 조종은 완주한다");
    Check(pro.Elapsed() > 25 && pro.Elapsed() < 45,
          "유격: 완주 시간이 적당하다 (" + std::to_string(pro.Elapsed()) + "초)");
    Check(maxRope > 3.5, "유격: 밧줄 꼭대기까지 오른다");
}

void BoatRhythmMatters() {
    std::mt19937 rng(9);
    std::vector<Cue> cues;
    std::string msg;
    Boat good, idle;
    good.Reset();
    idle.Reset();
    for (int i = 0; i < 60 * 30; ++i) {
        good.Step(good.Autopilot(), Dt, rng, cues, msg);
        idle.Step({}, Dt, rng, cues, msg);
    }
    Check(good.StartDistance - good.Distance() > (idle.StartDistance - idle.Distance()) * 1.6,
          "IBS: 박자 맞춰 저으면 훨씬 빠르다");
    Check(good.Perfects() > good.Strokes() * .8, "IBS: 자동 조종은 대부분 완벽 박자");
    Boat spam;
    spam.Reset();
    for (int i = 0; i < 60 * 10; ++i)
        spam.Step({.action = i % 3 == 0}, Dt, rng, cues, msg);
    Check(spam.Perfects() < spam.Strokes() / 3, "IBS: 마구 누르면 박자가 엉킨다");
}

void RangeHitsAndMisses() {
    std::mt19937 rng(11);
    std::vector<Cue> cues;
    std::string msg;
    const Vec3 p = Range::AimPoint(0, 0, 25);
    Check(std::abs(p.z + 25) < 1e-9 && std::abs(p.y - Range::EyeHeight) < 1e-9,
          "사격: 정면 조준선은 25m 평면 눈높이를 지난다");
    Range range;
    range.Reset(rng);
    for (int i = 0; i < 60 * 120 && !range.Done(); ++i)
        range.Step(range.Autopilot(), Dt, rng, cues, msg);
    Check(range.Done(), "사격: 열 표적이 모두 지나간다");
    Check(range.Hits() >= 8, "사격: 침착하게 조준하면 대부분 맞힌다 (" +
                                 std::to_string(range.Hits()) + ")");
    Range wild;
    wild.Reset(rng);
    for (int i = 0; i < 60 * 120 && !wild.Done(); ++i)
        wild.Step({.action = i % 10 == 0, .lookX = .004 * ((i / 40) % 2 ? 1 : -1)}, Dt, rng,
                  cues, msg);
    Check(wild.Hits() < 4, "사격: 막 쏘면 거의 못 맞힌다");
    Check(wild.Ammo() == 0, "사격: 탄은 20발");
}

void ThrowingFlow() {
    std::vector<Cue> cues;
    std::string msg;
    Throwing t;
    t.Reset();
    for (int i = 0; i < 60 * 40 && t.GetPhase() != Throwing::Phase::Done; ++i)
        t.Step(t.Autopilot(), Dt, cues, msg);
    Check(t.GetPhase() == Throwing::Phase::Done, "투척: 수류탄과 연막탄을 마친다");
    Check(t.GrenadeMiss() < 4, "투척: 자동 조종 수류탄은 구덩이 근처 (" +
                                   std::to_string(t.GrenadeMiss()) + "m)");
    Check(t.SmokeMiss() < 4, "투척: 연막탄은 표시 근처 (" + std::to_string(t.SmokeMiss()) + "m)");
    Check(t.Covered(), "투척: 던진 뒤 엎드린다");
    Check(t.Score() > 60, "투척: 점수 " + std::to_string(t.Score()));

    // 엎드리지 않으면 감점
    Throwing lazy;
    lazy.Reset();
    for (int i = 0; i < 60 * 40 && lazy.GetPhase() != Throwing::Phase::Done; ++i) {
        auto c = lazy.Autopilot();
        c.crouch = false;
        lazy.Step(c, Dt, cues, msg);
    }
    Check(lazy.Score() < t.Score() - 10, "투척: 엎드리지 않으면 감점");
}

void WholeCamp() {
    Game game(1949);
    for (const auto stage : {Stage::Entry, Stage::Course, Stage::Boat, Stage::Range, Stage::Grenade})
        Play(game, stage, 240);
    for (int i = 0; i < ScoredStages; ++i)
        Check(game.Results()[size_t(i)].score > 50,
              "전체: " + std::to_string(i) + "단계 점수 " +
                  std::to_string(game.Results()[size_t(i)].score));
    Check(game.Total() > 70, "전체: 자동 조종 총점 " + std::to_string(game.Total()));
    Check(game.Best() == game.Total(), "전체: 최고 기록 저장");
    std::printf("총점 %d (%s)\n", game.Total(), std::string(game.Grade()).c_str());
    for (const auto& r : game.Results())
        std::printf("  %3d  %s\n", r.score, r.detail.c_str());
}
} // namespace

int main() {
    EntryReactionsAreScored();
    CourseNeedsEveryObstacleSkill();
    BoatRhythmMatters();
    RangeHitsAndMisses();
    ThrowingFlow();
    WholeCamp();
    if (failures)
        std::fprintf(stderr, "%d failure(s)\n", failures);
    else
        std::printf("BootCamp rules OK\n");
    return failures ? 1 : 0;
}
