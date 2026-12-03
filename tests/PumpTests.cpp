/** @brief Behaviour of the pump, independent of any logging library. */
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
}  // namespace

int main() {
    try {
        using pump::Outcome;
        Motor      motor;
        pump::Pump device{motor};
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
        require(device.stop() == Outcome::Done, "stop");
        return 0;
    } catch (const std::exception& error) {
        std::println(std::cerr, "{}", error.what());
        return 1;
    }
}
