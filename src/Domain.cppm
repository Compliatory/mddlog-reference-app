/** @brief Business behaviour of a simulated infusion pump. Not a medical device. */
export module pump.domain;

import std;

export namespace pump {

inline constexpr std::uint32_t maximumRate = 1'200'000;  // microlitres per hour

enum class State : std::uint8_t { Idle, Programmed, Infusing };
enum class Outcome : std::uint8_t { Done, InvalidState, InvalidRate, ActuatorFault };

/** @brief The motor the host provides. */
class Actuator {
public:
    Actuator()                                         = default;
    Actuator(const Actuator&)                          = delete;
    Actuator& operator=(const Actuator&)               = delete;
    Actuator(Actuator&&)                               = delete;
    Actuator& operator=(Actuator&&)                    = delete;
    virtual ~Actuator()                                = default;
    [[nodiscard]] virtual bool run(std::uint32_t rate) = 0;
    [[nodiscard]] virtual bool halt()                  = 0;
};

class Pump {
public:
    explicit Pump(Actuator& motor) noexcept : actuator(motor) {}

    [[nodiscard]] State state() const noexcept {
        return current;
    }

    [[nodiscard]] Outcome program(std::uint32_t requestedRate) {
        if (current == State::Infusing)
            return Outcome::InvalidState;
        if (requestedRate == 0 || requestedRate > maximumRate)
            return Outcome::InvalidRate;
        rate    = requestedRate;
        current = State::Programmed;
        return Outcome::Done;
    }

    [[nodiscard]] Outcome start() {
        if (current != State::Programmed)
            return Outcome::InvalidState;
        if (!actuator.run(rate))
            return Outcome::ActuatorFault;
        current = State::Infusing;
        return Outcome::Done;
    }

    /** @brief Safety action: a failed halt keeps the pump in Infusing. */
    [[nodiscard]] Outcome stop() {
        if (current != State::Infusing)
            return Outcome::InvalidState;
        if (!actuator.halt())
            return Outcome::ActuatorFault;
        current = State::Programmed;
        return Outcome::Done;
    }

private:
    Actuator&     actuator;
    State         current = State::Idle;
    std::uint32_t rate    = 0;
};

}  // namespace pump
