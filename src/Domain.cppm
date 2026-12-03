/** @brief Business behaviour of a simulated infusion pump. Not a medical device. */
export module pump.domain;

import std;
export import pump.trail;

export namespace pump {

inline constexpr std::uint32_t maximumRate = 1'200'000;  // microlitres per hour

enum class State : std::uint8_t { Idle, Programmed, Infusing };
enum class Outcome : std::uint8_t { Done, InvalidState, InvalidRate, ActuatorFault, AuditRefused };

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
    Pump(Actuator& motor, Trail& audit) noexcept : actuator(motor), trail(audit) {}

    [[nodiscard]] State state() const noexcept {
        return current;
    }

    [[nodiscard]] Outcome program(std::uint32_t requestedRate) {
        if (current == State::Infusing)
            return Outcome::InvalidState;
        if (requestedRate == 0 || requestedRate > maximumRate)
            return Outcome::InvalidRate;
        if (!mayAct(Operation::Program))
            return Outcome::AuditRefused;
        rate    = requestedRate;
        current = State::Programmed;
        trail.completed(Operation::Program, true);
        return Outcome::Done;
    }

    [[nodiscard]] Outcome start() {
        if (current != State::Programmed)
            return Outcome::InvalidState;
        if (!mayAct(Operation::Start))
            return Outcome::AuditRefused;
        const bool running = actuator.run(rate);
        trail.completed(Operation::Start, running);
        if (!running)
            return Outcome::ActuatorFault;
        current = State::Infusing;
        return Outcome::Done;
    }

    /** @brief Safety action: never blocked by the audit trail. A failed halt keeps the pump in Infusing. */
    [[nodiscard]] Outcome stop() {
        if (current != State::Infusing)
            return Outcome::InvalidState;
        // A refused request does not delay the halt; its missing outcome is counted below.
        (void)trail.requested(Operation::Stop);
        const bool halted = actuator.halt();
        trail.completed(Operation::Stop, halted);
        if (!halted)
            return Outcome::ActuatorFault;
        current = State::Programmed;
        return Outcome::Done;
    }

private:
    /** @brief Host policy: no new action without its request admitted, nor after an unacknowledged gap. */
    [[nodiscard]] bool mayAct(Operation operation) {
        return trail.unrecordedOutcomes() == 0 && trail.requested(operation);
    }

    Actuator&     actuator;
    Trail&        trail;
    State         current = State::Idle;
    std::uint32_t rate    = 0;
};

}  // namespace pump
