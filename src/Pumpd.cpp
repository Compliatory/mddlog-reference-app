/**
 * @brief Composition point of the simulated pump: storage, witness, audit service and operator
 * commands read from standard input. All audit configuration and maintenance live here.
 */
#include <cerrno>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

import std;
import pump.domain;
import mddlog.adapter.auditservice;
import mddlog.adapter.filestoragemedium;
import mddlog.adapter.unixanchorprovider;

namespace {
using namespace mddlog::adapter;
constexpr std::size_t segmentBytes = 8192;

class SystemClock final : public pump::Clock {
public:
    std::chrono::nanoseconds monotonic() override {
        return std::chrono::steady_clock::now() - begin;
    }
    std::chrono::sys_time<std::chrono::nanoseconds> civil() override {
        return std::chrono::time_point_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now()) + jump;
    }
    /** @brief Simulation only: move the civil clock to exercise doubtful time. */
    void shift(std::chrono::seconds amount) noexcept {
        jump += amount;
    }

private:
    std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
    std::chrono::seconds                  jump{};
};

class SimulatedMotor final : public pump::Actuator {
public:
    bool run(std::uint32_t /*rate*/) override {
        return healthy;
    }
    bool halt() override {
        return healthy;
    }
    bool healthy = true;
};

struct Options {
    std::string journal;
    std::string state;
    std::string socket;
    std::string provider;
    uid_t       serverUid = 0;
    std::string boot;
    std::size_t segments      = 32;
    bool        rotate        = false;
    bool        qualifiedSync = false;
};

template <class Number>
Number number(std::string_view text) {
    Number     value{};
    const auto parsed = std::from_chars(text.data(), std::to_address(text.end()), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != std::to_address(text.end()))
        throw std::invalid_argument("not a number");
    return value;
}

Options parse(std::span<char*> arguments) {
    Options options;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view name{arguments[i]};
        if (name == "--rotate") {
            options.rotate = true;
        } else if (name == "--declare-qualified-fsync") {
            options.qualifiedSync = true;
        } else {
            if (i + 1 == arguments.size())
                throw std::invalid_argument("missing value");
            const std::string_view value{arguments[++i]};
            if (name == "--journal")
                options.journal = value;
            else if (name == "--state")
                options.state = value;
            else if (name == "--witness")
                options.socket = value;
            else if (name == "--provider")
                options.provider = value;
            else if (name == "--server-uid")
                options.serverUid = number<uid_t>(value);
            else if (name == "--boot")
                options.boot = value;
            else if (name == "--segments")
                options.segments = number<std::size_t>(value);
            else
                throw std::invalid_argument("unknown option");
        }
    }
    if (options.journal.empty() || options.state.empty() || options.socket.empty() || options.provider.empty() || options.boot.empty())
        throw std::invalid_argument("--journal, --state, --witness, --provider, --server-uid and --boot are required");
    return options;
}

std::string_view name(pump::Outcome outcome) {
    switch (outcome) {
        case pump::Outcome::Done:
            return "Done";
        case pump::Outcome::InvalidState:
            return "InvalidState";
        case pump::Outcome::InvalidRate:
            return "InvalidRate";
        case pump::Outcome::ActuatorFault:
            return "ActuatorFault";
        case pump::Outcome::AuditRefused:
            return "AuditRefused";
    }
    return "Unknown";
}

/**
 * @brief Evidence that the last session left no unacknowledged gap. It is consumed at start and
 * written again only by a complete stop, so a crash, a lost file or a first start all mean "unknown".
 */
class CleanMarker {
public:
    explicit CleanMarker(const std::filesystem::path& directory) : folder(directory), file(directory / "clean") {}

    /** @brief Whether the marker was there; it is durably removed before returning. */
    [[nodiscard]] bool consume() const {
        const bool present = std::filesystem::remove(file);
        sync(folder);
        return present;
    }

    void write() const {
        const int created = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (created < 0 || ::close(created) != 0)
            throw std::runtime_error("cannot record a clean stop");
        sync(folder);
    }

private:
    static void sync(const std::filesystem::path& directory) {
        const int  handle = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        const bool done   = handle >= 0 && ::fsync(handle) == 0;
        if (handle >= 0)
            (void)::close(handle);
        if (!done)
            throw std::runtime_error("cannot synchronize the state directory");
    }

    std::filesystem::path folder;
    std::filesystem::path file;
};

void reply(const std::string& line) {
    std::cout << line << '\n' << std::flush;
}

int run(const Options& options) {
    // --- Composition ------------------------------------------------------------------------
    // QualifiedFsync is the integrator's declaration after qualifying the whole storage stack.
    // This application has qualified none: tests pass the flag to exercise anchoring.
    auto medium = FileStorageMedium::create({.directory       = options.journal,
                                             .maxSegments     = options.segments,
                                             .maxSegmentBytes = segmentBytes,
                                             .maxReadBytes    = segmentBytes,
                                             .durability      = options.qualifiedSync ? FileDurability::QualifiedFsync : FileDurability::Unqualified});
    if (!medium)
        throw std::runtime_error(std::format("storage: issue {}", std::to_underlying(medium.error().issue)));
    UnixAnchorProvider provider{
        {.socketPath = options.socket, .providerId = options.provider, .serverUid = options.serverUid}
    };
    SystemClock     clock;
    pump::AuditRing ring{"pump/boot-" + options.boot};
    StorageConfig   storage;
    storage.segmentSize        = segmentBytes;
    storage.segmentCount       = options.segments;
    storage.maxProducerStreams = 1;
    storage.sync               = {.recordBound = 1, .ageBound = std::chrono::milliseconds{50}};
    storage.ledger             = LedgerConfig{.streamId = "ledger/boot-" + options.boot, .time = {}};
    storage.provider           = &provider;
    storage.retention.rotate   = options.rotate;
    auto service               = AuditService::create(**medium,
                                                      {.storage           = std::move(storage),
                                                       .anchorAgeBound    = std::chrono::milliseconds{50},
                                                       .maxRecordsPerRing = pump::trailCapacity,
                                                       .capacityPolicy    = options.rotate ? AuditCapacityPolicy::RelieveDeclared : AuditCapacityPolicy::KeepPending,
                                                       .anchorPeriod      = std::chrono::milliseconds{100}});
    if (!service)
        throw std::runtime_error(std::format("audit service: issue {}", std::to_underlying(service.error().issue)));
    if ((*service)->addRing(ring) != AuditServiceRegistration::Registered)
        throw std::runtime_error("audit ring refused");
    SimulatedMotor motor;
    pump::Trail    trail{ring, clock, "operator-1"};
    pump::Pump     device{motor, trail};
    CleanMarker    marker{options.state};
    if (!marker.consume())
        trail.previousSessionUncertain();

    // --- Host loop --------------------------------------------------------------------------
    bool held    = false;  // Simulation only: a host that stops servicing the audit trail.
    bool running = true;
    auto execute = [&](std::string_view line) {
        const auto space    = line.find(' ');
        const auto command  = line.substr(0, space);
        const auto argument = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
        if (command == "program") {
            reply(std::format("program {}", name(device.program(number<std::uint32_t>(argument)))));
        } else if (command == "start") {
            reply(std::format("start {}", name(device.start())));
        } else if (command == "stop") {
            reply(std::format("stop {}", name(device.stop())));
        } else if (command == "fault" || command == "repair") {
            motor.healthy = command == "repair";
            reply(std::string{command});
        } else if (command == "hold" || command == "release") {
            held = command == "hold";
            reply(std::string{command});
        } else if (command == "ack") {
            trail.acknowledgeGap();
            reply("ack");
        } else if (command == "jump") {
            clock.shift(std::chrono::seconds{number<std::int64_t>(argument)});
            reply("jump");
        } else if (command == "health") {
            const auto health = (*service)->health();
            reply(std::format("health handedOff={} pending={} unconfirmed={} unanchored={} losses={} noSpace={} reclaimed={} unrecorded={} gap={}",
                              health.delivery.handedOff,
                              health.delivery.pendingInRings,
                              health.unconfirmed,
                              health.unanchored,
                              health.delivery.reportedLosses,
                              health.storage.counters.noSpace,
                              health.storage.counters.segmentsReclaimed,
                              trail.unrecordedOutcomes(),
                              trail.hasGap()));
        } else if (command == "quit") {
            running = false;
        } else {
            reply("unknown");
        }
    };
    std::string buffered;
    reply("ready");
    while (running) {
        pollfd    input{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
        const int answered = ::poll(&input, 1, 20);
        if (answered < 0 && errno != EINTR)
            break;
        if (answered > 0) {
            std::array<char, 256> bytes{};
            const auto            count = ::read(STDIN_FILENO, bytes.data(), bytes.size());
            if (count <= 0)
                break;
            buffered.append(bytes.data(), static_cast<std::size_t>(count));
        }
        for (auto end = buffered.find('\n'); running && end != std::string::npos; end = buffered.find('\n')) {
            const auto line = buffered.substr(0, end);
            buffered.erase(0, end + 1);
            // The audit trail is serviced between commands and while idle, never by the pump.
            if (!held)
                (void)(*service)->poll();
            execute(line);
        }
        if (running && !held)
            (void)(*service)->poll();
    }

    // --- Shutdown: producers are quiescent ----------------------------------------------------
    const auto stopped = (*service)->stop(std::size_t{16});
    if (!trail.hasGap() && stopped.closed && stopped.status == AuditStopStatus::Completed && stopped.health.delivery.pendingInRings == 0
        && stopped.health.unconfirmed == 0)
        marker.write();
    reply(std::format("closed={} status={} pending={} unconfirmed={} unanchored={}",
                      stopped.closed,
                      std::to_underlying(stopped.status),
                      stopped.health.delivery.pendingInRings,
                      stopped.health.unconfirmed,
                      stopped.health.unanchored));
    return stopped.closed ? 0 : 3;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const std::span arguments{argv, static_cast<std::size_t>(argc)};
        return run(parse(arguments.subspan(1)));
    } catch (const std::exception& error) {
        std::println(std::cerr, "pumpd: {}", error.what());
        return 2;
    }
}
