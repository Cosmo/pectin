#include "fan_control.hpp"
#include "smc_keys.hpp"
#include <cassert>
#include <cstring>
#include <fstream>
#include <vector>

using namespace pectin::fan;
using namespace pectin::smc;

static void directory() {
    Telemetry ft{};
    const auto count = active_key_count(false,ft);
    assert(find_key_by_code(fourcc('F','N','u','m'),false,ft)->data_size == 1);
    assert(!find_key_by_code(fourcc('F','0','A','c'),false,ft));
    assert(!find_key_by_code(fourcc('F','0','m','d'),false,ft));
    assert(!find_key_by_index(count,false,ft));
    assert(!find_key_by_code(fourcc('M','S','H','P'),false,ft));
    ft.active = ft.automatic = true;
    assert(active_key_count(false,ft) == count+1);
    const auto *high = find_key_by_code(fourcc('M','S','H','P'),false,ft);
    assert(high && high->data_type == kTypeUi8 && high->data_size == 1 && attributes(high->kind,ft) == 0x80);
    ft.measured = true;
    assert(active_key_count(false,ft) == count+3);
    assert(attributes(KeyKind::FanMode,ft) == 0x80);
    const auto *ac = find_key_by_code(fourcc('F','0','A','c'),false,ft);
    assert(ac && ac->data_type == kTypeFlt && attributes(ac->kind,ft) == 0x84);
    ft.controllable = true;
    ft.min_rpm = 3000;
    ft.max_rpm = 8000;
    assert(active_key_count(false,ft) == count+6);
    for (auto k : {fourcc('F','0','M','n'),fourcc('F','0','M','x')}) {
        const auto *limit = find_key_by_code(k,false,ft);
        assert(limit && limit->data_type == kTypeFlt && limit->data_size == 4);
    }
    assert(attributes(KeyKind::FanMinRpm,ft) == 0x84 && attributes(KeyKind::FanMaxRpm,ft) == 0x85);
    const auto *mode = find_key_by_code(fourcc('F','0','m','d'),false,ft);
    assert(mode && mode->data_size == 1 && attributes(mode->kind,ft) == 0xd0);
    const auto *target = find_key_by_code(fourcc('F','0','T','g'),false,ft);
    assert(target && target->data_size == 4 && attributes(target->kind,ft) == 0xd4);
    for (auto k : {fourcc('F','0','M','d'),fourcc('F','0','I','D')}) assert(!find_key_by_code(k,false,ft));
    for (unsigned i=0; i<count+6; ++i) {
        const auto *key = find_key_by_index(i,false,ft);
        assert(key && find_key_by_code(key->key,false,ft) == key);
    }
    const auto *heat = find_key_by_code(fourcc('m','T','P','L'),false,ft);
    assert(heat && heat->data_type == 0x73693332 /* si32, as on a Mac */ && heat->data_size == 4 && attributes(heat->kind,ft) == 0x85);
    const auto *modes = find_key_by_code(fourcc('z','E','T','M'),false,ft);
    assert(modes && modes->data_type == 0x6865785f /* hex_, as on a Mac */ && modes->data_size == 120);
    assert(attributes(modes->kind,ft) == 0x40);
    // As thermalmonitord of 26B131 writes it: 29 entries, Low Power in the 19th, High Power in the 28th.
    uint8_t written[120] = {29,1,7,0};
    EnergyMode energy{true,true};
    assert(energy_mode(written,energy) && !energy.low && !energy.high);
    written[114] = 0x80, written[115] = 0x3f;
    assert(energy_mode(written,energy) && !energy.low && energy.high);
    written[114] = written[115] = 0;
    written[78] = 0x80, written[79] = 0x3f;
    assert(energy_mode(written,energy) && energy.low && !energy.high);
    written[0] = 27;
    assert(!energy_mode(written,energy));
    const uint8_t rpm[] = {0,0xd0,0x10,0x45}, nan[] = {0,0,0xc0,0x7f}, neg[] = {0,0,0x80,0xbf}, off[] = {0,0,0,0};
    assert(target_rpm(rpm) == 2317 && target_rpm(off) == 0);
    assert(target_rpm(nan) == UINT32_MAX && target_rpm(neg) == UINT32_MAX);
}

// A fan that takes a few seconds to change its speed and needs some power to turn at all.
struct Fan {
    Controller ctrl{};
    unsigned stall = 40, speed{};
    unsigned settled(unsigned duty) const { return duty < stall ? 0 : 1200 + 27*duty - duty*duty/50; }
    void run(const Config &c, unsigned temp, unsigned seconds) {
        while (seconds--) {
            ctrl.sample(c,temp,speed);
            const int target = static_cast<int>(settled(ctrl.state.duty));
            speed = static_cast<unsigned>(static_cast<int>(speed) + (target - static_cast<int>(speed)) * 7/10);
            if (!target && speed < 300) speed = 0;
        }
    }
    bool near(unsigned rpm) const { return speed > rpm*96/100 && speed < rpm*104/100; }
};

static void measurement(const Config &c) {
    Fan fan{};
    fan.run(c,45000,1);
    assert(fan.ctrl.state.duty == 255 && fan.ctrl.measuring() && !fan.ctrl.state.controllable);
    fan.run(c,45000,17);
    assert(!fan.ctrl.measuring() && fan.ctrl.state.controllable && !fan.ctrl.state.duty);
    const auto low = fan.ctrl.state.min_rpm, high = fan.ctrl.state.max_rpm;
    assert(low >= fan.settled(75) && low < fan.settled(75)*104/100);
    assert(high <= fan.settled(255) && high > fan.settled(255)*96/100);

    // No speed signal: nothing to show or control, and the curve still applies.
    Controller silent{};
    for (unsigned i=0; i<10; ++i) silent.sample(c,62000,0);
    assert(!silent.measuring() && !silent.state.measured && !silent.state.controllable && silent.state.duty == 125);

    // Stands still at the slowest step: full speed, and no control.
    Fan weak{};
    weak.stall = 100;
    weak.run(c,45000,20);
    assert(!weak.ctrl.measuring() && weak.ctrl.state.measured && !weak.ctrl.state.controllable);

    // A failed temperature reading only delays the measurement.
    Fan late{};
    late.run(c,0,3);
    assert(late.ctrl.state.duty == 255 && late.ctrl.measuring());
    late.run(c,45000,18);
    assert(late.ctrl.state.controllable);
}

// The calls that Stats makes, in its order.
static void stats(const Config &c) {
    Fan fan{};
    auto mode = [&](unsigned m){ return fan.ctrl.request(true,m,true); };
    auto speed = [&](unsigned rpm){ return fan.ctrl.request(false,rpm,true); };
    assert(mode(1) == Result::Unavailable);
    fan.run(c,45000,20);
    const auto low = fan.ctrl.state.min_rpm, high = fan.ctrl.state.max_rpm;
    assert(fan.ctrl.request(true,1,false) == Result::Denied);
    assert(mode(2) == Result::Invalid && speed(4300) == Result::Denied);
    assert(mode(1) == Result::Success);
    for (unsigned rpm : {4000u,5500u,3600u,high,low}) {
        assert(speed(rpm) == Result::Success);
        fan.run(c,45000,16);
        assert(fan.near(rpm));
    }
    assert(speed(high+500) == Result::Success && fan.ctrl.state.requested_rpm == high);
    assert(speed(low-500) == Result::Success && fan.ctrl.state.requested_rpm == low);
    assert(speed(UINT32_MAX) == Result::Invalid);
    // Slower than the curve, or off.
    fan.run(c,62000,10);
    assert(fan.ctrl.state.duty == 75);
    assert(speed(0) == Result::Success);
    fan.run(c,62000,10);
    assert(fan.ctrl.state.manual && !fan.ctrl.state.duty && !fan.speed);
    fan.run(c,76000,6);
    assert(fan.ctrl.state.manual && fan.ctrl.state.duty == 75 && fan.speed);
    fan.run(c,79000,2);
    assert(fan.ctrl.state.duty == 165);
    fan.run(c,72000,2);
    assert(fan.ctrl.state.duty == 75);
    fan.run(c,70000,6);
    assert(!fan.ctrl.state.duty);
    assert(mode(0) == Result::Success && speed(0) == Result::Success);
    assert(!fan.ctrl.state.manual && !fan.ctrl.state.requested_rpm);
    fan.run(c,62000,10);
    assert(fan.ctrl.state.duty == 125);

    // Too hot: full speed and automatic control.
    assert(mode(1) == Result::Success && speed(low) == Result::Success);
    fan.run(c,82000,1);
    assert(fan.ctrl.state.duty == 255 && !fan.ctrl.state.manual && mode(1) == Result::Unavailable);
    fan.run(c,73000,2);
    assert(fan.ctrl.state.duty == 255);
    fan.run(c,52000,5);
    assert(fan.ctrl.state.duty == 75);
}

static void high_power_curve(const Config &c) {
    Fan fan{};
    fan.run(c,45000,20);
    assert(!fan.ctrl.state.duty);
    fan.ctrl.high_power = true;
    const unsigned temps[] = {39999,40000,50000,57500,65000}, levels[] = {0,75,125,175,250};
    for (unsigned i=0; i<5; ++i) {
        fan.run(c,temps[i],1);
        assert(fan.ctrl.state.duty == levels[i]);
    }
    fan.run(c,35000,6);
    assert(fan.ctrl.state.duty == 75);
    fan.run(c,34999,6);
    assert(!fan.ctrl.state.duty);

    // A speed chosen in an app and the emergency keep their temperatures.
    assert(fan.ctrl.request(true,1,true) == Result::Success && fan.ctrl.request(false,0,true) == Result::Success);
    fan.run(c,75999,6);
    assert(fan.ctrl.state.manual && !fan.ctrl.state.duty);
    assert(fan.ctrl.request(true,0,true) == Result::Success);
    fan.run(c,81999,2);
    assert(fan.ctrl.state.duty == 250 && fan.ctrl.condition != Condition::Emergency);
    fan.run(c,82000,1);
    assert(fan.ctrl.state.duty == 255 && fan.ctrl.condition == Condition::Emergency);

    fan.ctrl.high_power = false;
    fan.run(c,62000,6);
    assert(fan.ctrl.state.duty == 125);
}

static void controller(const Config &c) {
    Trips t{};
    unsigned previous = 0;
    for (auto step : c.steps) {
        assert(t.update(c,step.enter-1) == previous);
        assert(t.update(c,step.enter) == step.level);
        assert(t.update(c,step.enter-step.hysteresis) == step.level);
        assert(t.update(c,step.enter-step.hysteresis-1) == previous);
        previous = step.level;
    }
    assert(t.update(c,80000) == 250 && t.update(c,40000) == 0);
    assert(pwm_ticks(c.period_ns,0) == 0 && pwm_ticks(c.period_ns,255) == 2078);
    assert(pwm_ticks(c.period_ns,75) == 611 && pwm_ticks(c.period_ns,125) == 1019);
    Fan fan{};
    auto &ctrl = fan.ctrl;
    fan.run(c,40000,20);
    assert(ctrl.condition == Condition::Stopped && !ctrl.state.duty);
    for (unsigned i=0; i<4; ++i) ctrl.sample(c,60000,0);
    assert(ctrl.condition == Condition::MissingFeedback && ctrl.state.duty == 255);
    ctrl.sample(c,62000,5000);
    assert(ctrl.state.duty == 125);
    ctrl.sample(c,0,5000);
    assert(ctrl.state.duty == 125);
    ctrl.sample(c,UINT32_MAX,5000);
    assert(ctrl.state.duty == 255 && !ctrl.state.controllable);
    ctrl.sample(c,50000,5000);
    assert(ctrl.state.duty == 75);
    ctrl.sample(c,c.critical,3500);
    assert(ctrl.state.duty == 255 && ctrl.condition == Condition::Emergency);

    // EMA temperature smoothing: single 1-tick spike doesn't trip 60 C immediately,
    // sustained heat does, and critical/vhot bypasses smoothing immediately.
    TempFilter tf{};
    assert(tf.update(58000, c.critical) == 58000);
    assert(tf.update(61000, c.critical) < 60000);
    for (unsigned i = 0; i < 10; ++i) (void)tf.update(61000, c.critical);
    assert(tf.filtered >= 60500);
    assert(tf.update(76000, c.critical) == 76000);
    assert(tf.update(0, c.critical) == 0);

    // PWM slew-rate limiting: smooth glide between steps, instant spin-up from 0,
    // clean cutoff to 0 on spindown, and instant snap on emergency.
    SlewLimiter sl{};
    assert(sl.step(125) == 75);
    assert(sl.step(125) == 85);
    for (unsigned i = 0; i < 4; ++i) (void)sl.step(125);
    assert(sl.current == 125);
    assert(sl.step(75) == 117);
    for (unsigned i = 0; i < 8; ++i) (void)sl.step(75);
    assert(sl.current == 75);
    for (unsigned i = 0; i < 6; ++i) (void)sl.step(0);
    assert(sl.current == 0);
    assert(sl.step(255) == 255);
    assert(sl.step(75, true) == 75);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<uint8_t> data(std::istreambuf_iterator<char>(input),{});
    assert(!data.empty());
    const Config c = discover({data.data(),static_cast<uint32_t>(data.size())});
    auto test = [&](const char *name){return strcmp(argv[2],name)==0;};
    if (test("unknown")) assert(c.route == Route::Unknown);
    else if (test("disabled")) assert(c.route == Route::Disabled);
    else if (test("external")) assert(c.route == Route::Other);
    else {
        assert(c.route == Route::Connector);
        if (test("invalid")) {
            assert(!c.valid);
            Controller control{};
            control.sample(c,45000,0);
            assert(control.state.duty == 255 && !control.state.controllable);
            return 0;
        }
        assert(c.valid && c.poll_ms == 1000 && c.period_ns == 41566);
        if (test("stock")) {
            assert(c.tach);
            constexpr unsigned temps[] = {50000,60000,67500,75000}, levels[] = {75,125,175,250};
            for (unsigned i=0; i<4; ++i)
                assert(c.steps[i].enter == temps[i] && c.steps[i].level == levels[i] && c.steps[i].hysteresis == 5000);
            controller(c);
            measurement(c);
            stats(c);
            high_power_curve(c);
            directory();
        } else if (test("custom")) {
            Trips t{};
            assert(t.update(c,53000)==0 && t.update(c,54000)==90);
            assert(t.update(c,51000)==90 && t.update(c,50999)==0 && t.update(c,75000)==255);
        } else {
            assert(test("no-tach") && !c.tach);
            Controller control{};
            for (unsigned i=0; i<10; ++i) control.sample(c,62000,6000);
            assert(!control.state.measured && !control.state.controllable && control.state.duty==125);
            assert(!control.measuring());
        }
    }
}
