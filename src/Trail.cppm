/**
 * @brief The application's audit vocabulary and its refusal policy, in one place.
 *
 * Admission is an in-memory copy: it is neither execution nor durability.
 */
export module pump.trail;

import std;
export import mddlog.core.auditbinding;
export import pump.clock;

export namespace pump {

enum class Operation : std::uint8_t { Program, Start, Stop };

inline constexpr std::size_t trailCapacity = 8;
using AuditRing                            = mddlog::core::AuditRing<trailCapacity>;

class Trail {
public:
    /** @brief @p operatorId follows mddlog's identifier rules; an invalid one throws at composition. */
    Trail(AuditRing& destination, Clock& hostClock, std::string_view operatorId)
        : ring(destination), clock(hostClock), context(mddlog::core::AuditContext::create({.actor = operatorId, .target = "pump/motor"}).value()) {}

    /** @brief Whether the request was admitted. The caller decides what a refusal forbids. */
    [[nodiscard]] bool requested(Operation operation) {
        return record(operation, mddlog::core::AuditPhase::Requested);
    }

    /** @brief Record what actually happened. An outcome that cannot be recorded is counted. */
    void completed(Operation operation, bool succeeded) {
        if (!record(operation, succeeded ? mddlog::core::AuditPhase::Executed : mddlog::core::AuditPhase::Failed))
            ++lost;
    }

    /** @brief Outcomes of actions already performed that the trail does not hold. */
    [[nodiscard]] std::uint64_t unrecordedOutcomes() const noexcept {
        return lost;
    }

    /** @brief The host cannot establish that the previous session left no gap. */
    void previousSessionUncertain() noexcept {
        uncertain = true;
    }

    /** @brief Whether new actions are forbidden until the operator acknowledges. */
    [[nodiscard]] bool hasGap() const noexcept {
        return uncertain || lost != 0;
    }

    /** @brief The operator has taken note of the gap; new actions are allowed again. */
    void acknowledgeGap() noexcept {
        lost      = 0;
        uncertain = false;
    }

private:
    [[nodiscard]] bool record(Operation operation, mddlog::core::AuditPhase phase) {
        mddlog::core::AuditBinding binding{ring, descriptions.at(std::to_underlying(operation)), context};
        const auto                 elapsed = clock.monotonic();
        return binding.record(phase, clock.stamp(elapsed), {.monotonicTime = elapsed}).wasAdmitted();
    }

    [[nodiscard]] static mddlog::core::AuditDescription describe(std::string_view action) {
        return mddlog::core::AuditDescription::create({.category = mddlog::core::AuditCategory::Operator, .action = action}).value();
    }

    AuditRing&                                    ring;
    Clock&                                        clock;
    mddlog::core::AuditContext                    context;
    std::array<mddlog::core::AuditDescription, 3> descriptions{describe("pump.program"), describe("pump.start"), describe("pump.stop")};
    std::uint64_t                                 lost      = 0;
    bool                                          uncertain = false;
};

}  // namespace pump
