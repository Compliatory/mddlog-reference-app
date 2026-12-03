/** @brief Host time: civil time with its reliability, and elapsed time since startup. */
export module pump.clock;

import std;
export import mddlog.core.record;

export namespace pump {

class Clock {
public:
    Clock()                        = default;
    Clock(const Clock&)            = delete;
    Clock& operator=(const Clock&) = delete;
    Clock(Clock&&)                 = delete;
    Clock& operator=(Clock&&)      = delete;
    virtual ~Clock()               = default;

    [[nodiscard]] virtual std::chrono::nanoseconds                        monotonic() = 0;
    [[nodiscard]] virtual std::chrono::sys_time<std::chrono::nanoseconds> civil()     = 0;

    /**
     * @brief Civil time, doubtful once the civil clock has moved more than two seconds away from the
     * monotonic one, or went backwards, until the time is set again.
     */
    [[nodiscard]] mddlog::core::RawTime stamp(std::chrono::nanoseconds elapsed) {
        const auto now    = civil();
        const auto offset = now.time_since_epoch() - elapsed;
        if (!reference)
            reference = offset;
        if (std::chrono::abs(offset - *reference) > tolerance || (last && now < *last))
            doubtful = true;
        last = now;
        return doubtful ? mddlog::core::RawTime::doubtful(now) : mddlog::core::RawTime::available(now);
    }

    /** @brief The operator set the time: the current civil time becomes the reference. */
    void timeSet() noexcept {
        reference.reset();
        last.reset();
        doubtful = false;
    }

private:
    static constexpr std::chrono::seconds                          tolerance{2};
    std::optional<std::chrono::nanoseconds>                        reference;
    std::optional<std::chrono::sys_time<std::chrono::nanoseconds>> last;
    bool                                                           doubtful = false;
};

}  // namespace pump
