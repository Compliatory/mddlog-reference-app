/** @brief Behaviour of the pump, its audit trail and its refusal policy. */
import std;
import pump.domain;

namespace {
void require(bool value, std::string_view message) {
    if (!value)
        throw std::runtime_error(std::string{message});
}
struct Motor final : pump::Actuator {
    bool healthy = true;
    bool run(std::uint32_t /*rate*/) override {
        return healthy;
    }
    bool halt() override {
        return healthy;
    }
};
struct ManualClock final : pump::Clock {
    std::chrono::nanoseconds elapsed{};
    std::chrono::seconds     jumped{};
    std::chrono::nanoseconds monotonic() override {
        elapsed += std::chrono::seconds{1};
        return elapsed;
    }
    std::chrono::sys_time<std::chrono::nanoseconds> civil() override {
        return std::chrono::sys_time<std::chrono::nanoseconds>{std::chrono::seconds{1'000'000} + elapsed + jumped};
    }
};
std::vector<mddlog::core::AuditEvent> drain(pump::AuditRing& ring) {
    std::vector<mddlog::core::AuditEvent> events;
    const auto                            view = ring.drain();
    events.insert(events.end(), view.first().begin(), view.first().end());
    events.insert(events.end(), view.second().begin(), view.second().end());
    require(events.empty() || ring.acknowledge(view, view.size()), "acknowledge");
    return events;
}
}  // namespace

int main() {
    try {
        using mddlog::core::AuditPhase;
        using pump::Outcome;
        Motor           motor;
        ManualClock     clock;
        pump::AuditRing ring{"pump/test-1"};
        pump::Trail     trail{ring, clock, "operator-1"};
        pump::Pump      device{motor, trail};
        require(device.start() == Outcome::InvalidState, "start before programming");
        require(device.program(0) == Outcome::InvalidRate, "zero rate");
        require(device.program(pump::maximumRate + 1) == Outcome::InvalidRate, "excessive rate");
        require(device.program(1000) == Outcome::Done, "program");
        motor.healthy = false;
        require(device.start() == Outcome::ActuatorFault && device.state() == pump::State::Programmed, "failed start");
        motor.healthy = true;
        require(device.start() == Outcome::Done, "start");
        require(device.program(2000) == Outcome::InvalidState, "no reprogramming while infusing");
        motor.healthy = false;
        require(device.stop() == Outcome::ActuatorFault && device.state() == pump::State::Infusing, "failed stop");
        motor.healthy = true;
        // Eight events fill the ring exactly: program, failed start, start, failed stop.
        auto events = drain(ring);
        require(events.size() == pump::trailCapacity, "one request and one outcome per admitted action");
        require(events[2].action() == "pump.start" && events[2].phase() == AuditPhase::Requested, "start requested");
        require(events[3].phase() == AuditPhase::Failed, "start failed");
        require(events[5].phase() == AuditPhase::Executed && events[5].actor() == "operator-1", "start executed");
        require(events[5].monotonicTime().has_value(), "monotonic time");
        require(events[7].action() == "pump.stop" && events[7].phase() == AuditPhase::Failed, "stop failed");
        require(device.stop() == Outcome::Done, "stop");

        // Saturation: the host stops draining. New actions are refused, the safety stop is not.
        events = drain(ring);
        while (device.program(500) == Outcome::Done) {}
        require(device.program(500) == Outcome::AuditRefused, "refused while the trail is full");
        require(device.start() == Outcome::AuditRefused && device.state() == pump::State::Programmed, "no start without a request");
        (void)drain(ring);
        require(device.start() == Outcome::Done, "start after draining");
        for (std::size_t i = 0; i < pump::trailCapacity - 2; ++i)
            require(ring.tryRecord({.action = "test.fill", .target = "ring"}).wasAdmitted(), "fill");
        require(device.stop() == Outcome::Done, "stop is never blocked");
        require(trail.unrecordedOutcomes() == 1, "the missing outcome is counted");
        (void)drain(ring);
        require(device.start() == Outcome::AuditRefused, "unacknowledged gap");
        trail.acknowledgeGap();
        require(device.start() == Outcome::Done, "allowed after acknowledgement");

        // A civil clock jump marks the following events doubtful until the time is set.
        (void)drain(ring);
        clock.jumped = std::chrono::seconds{10};
        require(device.stop() == Outcome::Done, "stop after jump");
        events = drain(ring);
        require(events.front().time().availability() == mddlog::core::TimeAvailability::Doubtful, "doubtful time");
        clock.timeSet();
        require(device.start() == Outcome::Done, "start after time set");
        require(device.stop() == Outcome::Done, "stop after time set");
        (void)drain(ring);

        // A restart that cannot prove the previous session was complete forbids new actions.
        pump::Trail restarted{ring, clock, "operator-1"};
        pump::Pump  again{motor, restarted};
        restarted.previousSessionUncertain();
        require(again.program(1000) == Outcome::AuditRefused, "uncertain previous session");
        restarted.acknowledgeGap();
        require(again.program(1000) == Outcome::Done, "allowed after acknowledgement");
        (void)drain(ring);
        require(device.start() == Outcome::Done, "start again");
        require(drain(ring).front().time().availability() == mddlog::core::TimeAvailability::Available, "reliable again");
        return 0;
    } catch (const std::exception& error) {
        std::println(std::cerr, "{}", error.what());
        return 1;
    }
}
