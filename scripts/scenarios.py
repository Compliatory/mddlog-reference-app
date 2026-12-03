#!/usr/bin/env python3
"""Real-chain scenarios of mddlog#122: pump, files, witness and reader under separate Linux UIDs.

Run as root on a disposable machine. Each scenario provisions its own directories, drives the
real executables and records what it observed. Physical power loss is not exercised: SIGKILL ends
a process, not the storage stack.
"""

import argparse
import json
import os
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

WITNESS, WRITER, RETIRER, READER = 2001, 2002, 2003, 2004
PROVIDER = 'pump-site-witness'
BOOTS = range(1, 5)
REQUESTED, EXECUTED, FAILED = 0, 2, 3
ROLLED_BACK, INCOMPLETE, ANCHORED = 2, 6, 7


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def as_user(uid):
    return {'user': uid, 'group': uid, 'extra_groups': []}


class Lines:
    """A child process speaking one line per request, with a deadline on every read."""

    def __init__(self, command, uid):
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        **as_user(uid))
        self.pending = b''

    def read(self, timeout=15.0):
        deadline = time.monotonic() + timeout
        while b'\n' not in self.pending:
            remaining = deadline - time.monotonic()
            check(remaining > 0, 'no answer from process')
            if select.select([self.process.stdout], [], [], remaining)[0]:
                chunk = os.read(self.process.stdout.fileno(), 4096)
                if not chunk:
                    raise AssertionError(f'process ended: {self.process.wait(timeout=5)}')
                self.pending += chunk
        line, self.pending = self.pending.split(b'\n', 1)
        return line.decode()

    def ask(self, command):
        self.process.stdin.write(command.encode() + b'\n')
        self.process.stdin.flush()
        return self.read()

    def kill(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait(timeout=10)


class Site:
    def __init__(self, binaries):
        self.binaries = binaries
        self.root = Path(tempfile.mkdtemp(prefix='pump-site-'))
        self.root.chmod(0o711)
        for name, uid, mode in (('witness', WITNESS, 0o700), ('endpoint', WITNESS, 0o711),
                                ('journal', WRITER, 0o700), ('state', WRITER, 0o700), ('reader', READER, 0o700),
                                ('retained', READER, 0o700), ('bin', 0, 0o755)):
            path = self.root / name
            path.mkdir()
            os.chown(path, uid, uid)
            path.chmod(mode)
        for name, original in binaries.items():
            destination = self.root / 'bin' / name
            shutil.copyfile(original, destination)
            destination.chmod(0o755)
        self.socket = self.root / 'endpoint/socket'
        subprocess.run([self.tool('witness'), 'init', str(self.root / 'witness'), PROVIDER],
                       check=True, timeout=15, **as_user(WITNESS))
        self.witness = None
        self.pumps = []
        self.start_witness()

    def tool(self, name):
        return str(self.root / 'bin' / name)

    def start_witness(self):
        self.socket.unlink(missing_ok=True)
        streams = [f'{kind}/boot-{boot}' for boot in BOOTS for kind in ('pump', 'ledger')]
        self.witness = Lines([self.tool('witness'), 'serve', str(self.root / 'witness'),
                              str(self.socket), PROVIDER, str(WRITER), str(RETIRER), str(READER),
                              *streams], WITNESS)
        check(self.witness.read() == 'ready', 'witness not ready')

    def stop_witness(self):
        self.witness.process.send_signal(signal.SIGTERM)
        check(self.witness.process.wait(timeout=15) == 0, 'witness did not stop cleanly')

    def pump(self, boot, *extra, acknowledge=True):
        pump = Lines([self.tool('pumpd'), '--journal', str(self.root / 'journal'),
                      '--state', str(self.root / 'state'),
                      '--witness', str(self.socket), '--provider', PROVIDER,
                      '--server-uid', str(WITNESS), '--boot', str(boot),
                      '--declare-qualified-fsync', *extra], WRITER)
        self.pumps.append(pump)
        check(pump.read() == 'ready', 'pump not ready')
        if acknowledge:  # the operator acknowledges whatever the host could not establish
            check(pump.ask('ack') == 'ack', 'acknowledgement')
        return pump

    def image(self):
        """A reader-owned offline copy of the journal, as the CLI requires."""
        image = self.root / 'reader/image'
        shutil.rmtree(image, ignore_errors=True)
        shutil.copytree(self.root / 'journal', image)
        for path in (image, *image.rglob('*')):
            os.chown(path, READER, READER)
            path.chmod(0o700 if path.is_dir() else 0o600)
        return image

    def audit(self, *arguments, expect=None):
        result = subprocess.run([self.tool('audit'), *arguments], capture_output=True, text=True,
                                timeout=60, **as_user(READER))
        if expect is not None:
            check(result.returncode in expect,
                  f'mddlog-audit {arguments[0]} returned {result.returncode}: {result.stderr}\n'
                  f'{result.stdout[-3000:]}')
        return result

    def trust(self):
        return ['--socket', str(self.socket), '--provider-id', PROVIDER,
                '--server-uid', str(WITNESS)]

    def inspect(self, *extra, expect):
        result = self.audit('inspect', '--source', str(self.image()), '--format', 'json',
                            *self.trust(), *extra, expect=expect)
        return result.returncode, json.loads(result.stdout)

    def enroll_reader(self):
        self.audit('checkpoint-init', '--retained', str(self.root / 'retained'),
                   '--provider-id', PROVIDER, expect={0})
        return ['--retained', str(self.root / 'retained')]

    def close(self):
        for process in (*self.pumps, self.witness):
            if process:
                process.kill()
        shutil.rmtree(self.root, ignore_errors=True)


def fields(answer):
    return dict(item.split('=', 1) for item in answer.split()[1:])


def quit_pump(pump):
    answer = pump.ask('quit')
    values = dict(item.split('=', 1) for item in answer.split())
    check(pump.process.wait(timeout=30) in (0, 3), 'pump exit status')
    return values


def trail(projection, stream):
    return [(e['fields']['action'], e['fields']['phaseId'])
            for e in projection['events'] if e['streamId'] == stream and e['fields']]


def verdicts(projection):
    return {s['report']['streamId']: s['report']['verdictId']
            for s in projection['report']['streams']}


def all_verdicts(projection):
    """Verdicts of the journal's streams and of those only the witness or the reader still knows."""
    report = projection['report']
    return {**verdicts(projection),
            **{entry['streamId']: entry['verdictId'] for entry in report['unlisted']}}


def settle(pump, condition, timeout=15.0):
    deadline = time.monotonic() + timeout
    while True:
        values = fields(pump.ask('health'))
        if condition(values):
            return values
        check(time.monotonic() < deadline, f'pump health did not settle: {values}')
        time.sleep(0.1)


def executed_and_failed(site):
    """Requested then executed; requested then failed; reader enrolment, export and replay."""
    pump = site.pump(1)
    for command, answer in (('program 1000', 'program Done'), ('fault', 'fault'),
                            ('start', 'start ActuatorFault'), ('repair', 'repair'),
                            ('start', 'start Done'), ('stop', 'stop Done')):
        check(pump.ask(command) == answer, f'{command}: unexpected answer')
    settle(pump, lambda v: v['pending'] == '0' and v['unanchored'] == '0')
    closed = quit_pump(pump)
    check(closed['closed'] == 'true' and closed['unconfirmed'] == '0', f'stop: {closed}')
    retained = site.enroll_reader()
    code, projection = site.inspect(*retained, '--update-retained', expect={0, 4})
    check(trail(projection, 'pump/boot-1') == [
        ('pump.program', REQUESTED), ('pump.program', EXECUTED),
        ('pump.start', REQUESTED), ('pump.start', FAILED),
        ('pump.start', REQUESTED), ('pump.start', EXECUTED),
        ('pump.stop', REQUESTED), ('pump.stop', EXECUTED)], 'journal content')
    check(verdicts(projection)['pump/boot-1'] == ANCHORED, f'verdicts {verdicts(projection)}')
    archive = site.root / 'reader/archive.mda'
    site.audit('export', '--source', str(site.image()), '--format', 'evidence',
               '--output', str(archive), *site.trust(), expect={0, 4})
    replay = site.audit('verify', '--archive', str(archive), '--format', 'json', *site.trust(),
                        expect={0, 4})
    check(verdicts(json.loads(replay.stdout))['pump/boot-1'] == ANCHORED, 'replayed verdict')
    return {'inspectExit': code, 'stop': closed}


def refusal_and_saturation(site):
    """A host that stops servicing the trail: new actions refused, the safety stop is not."""
    pump = site.pump(1)
    check(pump.ask('program 1000') == 'program Done', 'program')
    check(pump.ask('start') == 'start Done', 'start')
    settle(pump, lambda v: v['pending'] == '0')
    pump.ask('hold')
    answers = [pump.ask('stop'), pump.ask('start'), pump.ask('stop'), pump.ask('start')]
    check(answers == ['stop Done', 'start Done', 'stop Done', 'start Done'], f'{answers}')
    # The ring (8) is now full: the pump is infusing and must still stop.
    check(pump.ask('stop') == 'stop Done', 'safety stop while the trail is full')
    check(pump.ask('start') == 'start AuditRefused', 'new action while the trail is full')
    values = fields(pump.ask('health'))
    check(values['unrecorded'] == '1', f'gap counted: {values}')
    pump.ask('release')
    settle(pump, lambda v: v['pending'] == '0')
    check(pump.ask('start') == 'start AuditRefused', 'gap not yet acknowledged')
    pump.ask('ack')
    check(pump.ask('start') == 'start Done', 'allowed after acknowledgement')
    check(pump.ask('stop') == 'stop Done', 'stop')
    return {'health': values, 'stop': quit_pump(pump)}


def doubtful_time(site):
    pump = site.pump(1)
    check(pump.ask('program 1000') == 'program Done', 'program')
    pump.ask('jump 30')
    check(pump.ask('start') == 'start Done', 'start')
    quit_pump(pump)
    _, projection = site.inspect(expect={0, 4})
    states = [(e['fields']['action'], e['fields']['timeStatus'])
              for e in projection['events'] if e['streamId'] == 'pump/boot-1']
    check(states[0][1] == 'available' and states[-1] == ('pump.start', 'doubtful'), f'{states}')
    check(all(e['fields']['monotonicTimeNs'] is not None
              for e in projection['events'] if e['streamId'] == 'pump/boot-1'), 'monotonic time')
    return {'time': states}


def restart_and_rollback(site):
    """Device restarts (clean and killed), reader restart from its store, then a restored journal."""
    pump = site.pump(1)
    check(pump.ask('program 1000') == 'program Done', 'program')
    settle(pump, lambda v: v['unanchored'] == '0' and v['pending'] == '0')
    quit_pump(pump)
    backup = site.root / 'backup'
    shutil.copytree(site.root / 'journal', backup)
    site.stop_witness()
    witness_backup = site.root / 'witness-backup'
    shutil.copytree(site.root / 'witness', witness_backup)
    site.start_witness()
    retained = site.enroll_reader()
    site.inspect(*retained, '--update-retained', expect={0, 4})

    pump = site.pump(2)
    check(pump.ask('program 2000') == 'program Done', 'program after restart')
    check(pump.ask('start') == 'start Done', 'start after restart')
    settle(pump, lambda v: v['unanchored'] == '0' and v['pending'] == '0')
    pump.kill()  # abrupt process end while infusing

    pump = site.pump(3, acknowledge=False)
    check(pump.ask('program 3000') == 'program AuditRefused', 'a killed session is not forgotten')
    check(pump.ask('ack') == 'ack', 'acknowledgement')
    check(pump.ask('program 3000') == 'program Done', 'program after abrupt end')
    settle(pump, lambda v: v['unanchored'] == '0' and v['pending'] == '0')
    quit_pump(pump)
    pump = site.pump(4, acknowledge=False)
    check(pump.ask('program 4000') == 'program Done', 'a complete stop needs no acknowledgement')
    quit_pump(pump)
    # Each CLI run is a new reader process restoring the persisted position.
    killed_code, killed = site.inspect(*retained, '--update-retained', expect={0, 3, 4})
    check(('pump.start', EXECUTED) in trail(killed, 'pump/boot-2'), 'record before the kill kept')

    # The journal alone goes back: the witness still holds the newer anchors.
    restore(backup, site.root / 'journal', WRITER)
    code, rolled = site.inspect(expect={3})
    # Streams the witness anchored and the restored journal lacks are reported incomplete.
    check(all_verdicts(rolled)['pump/boot-2'] == INCOMPLETE, f'journal rollback: {all_verdicts(rolled)}')

    # The witness goes back too: only the position the reader retained can tell.
    site.stop_witness()
    restore(witness_backup, site.root / 'witness', WITNESS)
    site.start_witness()
    forgotten_code, forgotten = site.inspect(expect={0, 4})
    both_code, both = site.inspect(*retained, expect={3})
    check({ROLLED_BACK, INCOMPLETE} & set(all_verdicts(both).values()),
          f'full rollback: {all_verdicts(both)}')
    return {'afterKillExit': killed_code, 'afterKillVerdicts': all_verdicts(killed),
            'journalRollbackExit': code, 'journalRollbackVerdicts': all_verdicts(rolled),
            'bothRolledBackWithoutRetainedExit': forgotten_code,
            'bothRolledBackWithoutRetainedVerdicts': all_verdicts(forgotten),
            'bothRolledBackWithRetainedExit': both_code,
            'bothRolledBackWithRetainedVerdicts': all_verdicts(both)}


def restore(source, destination, owner):
    for path in destination.iterdir():
        path.unlink()
    for path in source.iterdir():
        shutil.copyfile(path, destination / path.name)
        os.chown(destination / path.name, owner, owner)
        (destination / path.name).chmod(0o600)


def witness_unavailable(site):
    pump = site.pump(1)
    check(pump.ask('program 1000') == 'program Done', 'program')
    settle(pump, lambda v: v['unanchored'] == '0' and v['pending'] == '0')
    site.stop_witness()
    check(pump.ask('start') == 'start Done', 'the pump keeps working without the witness')
    check(pump.ask('stop') == 'stop Done', 'stop')
    down = settle(pump, lambda v: v['pending'] == '0' and int(v['unanchored']) > 0)
    site.start_witness()
    back = settle(pump, lambda v: v['unanchored'] == '0')
    return {'down': down, 'back': back, 'stop': quit_pump(pump)}


def cycles(pump, count):
    """Program repeatedly until an action is refused; return the number admitted."""
    for index in range(count):
        answer = pump.ask(f'program {1000 + index}')
        if answer != 'program Done':
            return index
    return count


def capacity_full(site):
    """Without retention the volume fills; the host sees refusals, never a silent overwrite."""
    pump = site.pump(1, '--segments', '8')
    admitted = cycles(pump, 600)
    check(admitted < 600, 'the volume never filled')
    values = fields(pump.ask('health'))
    check(pump.ask('program 1') == 'program AuditRefused', 'refusal persists while full')
    closed = quit_pump(pump)
    check(closed['closed'] == 'false' and int(closed['pending']) > 0,
          f'records kept pending must be reported at stop: {closed}')
    return {'admitted': admitted, 'health': values, 'stop': closed}


def retention(site):
    """With declared rotation, anchored prefixes are reclaimed and work continues."""
    pump = site.pump(1, '--segments', '8', '--rotate')
    for index in range(600):
        answer = pump.ask(f'program {1000 + index}')
        if answer != 'program Done':
            raise AssertionError(f'refused at {index}: {answer}; {pump.ask("health")}')
        if index % 4 == 3:
            settle(pump, lambda v: v['pending'] == '0' and int(v['unanchored']) <= 4)
    values = fields(pump.ask('health'))
    check(int(values['reclaimed']) > 0 and values['losses'] == '0', f'{values}')
    closed = quit_pump(pump)
    code, projection = site.inspect(expect={0, 3, 4})
    return {'health': values, 'stop': closed, 'inspectExit': code,
            'verdicts': verdicts(projection)}


SCENARIOS = (executed_and_failed, refusal_and_saturation, doubtful_time, restart_and_rollback,
             witness_unavailable, capacity_full, retention)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pumpd', required=True, type=Path)
    parser.add_argument('--witness', required=True, type=Path)
    parser.add_argument('--audit', required=True, type=Path)
    parser.add_argument('--results', required=True, type=Path)
    args = parser.parse_args()
    if os.geteuid() != 0:
        parser.error('root is required to separate the four authorities')
    binaries = {'pumpd': args.pumpd, 'witness': args.witness, 'audit': args.audit}
    results = {}
    for scenario in SCENARIOS:
        site = Site(binaries)
        try:
            results[scenario.__name__] = {'status': 'PASS', 'observed': scenario(site)}
        except Exception as error:  # record every scenario, then fail the run
            results[scenario.__name__] = {'status': 'FAIL', 'error': str(error)}
        finally:
            site.close()
        print(scenario.__name__, json.dumps(results[scenario.__name__]), flush=True)
    args.results.write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
    return 0 if all(r['status'] == 'PASS' for r in results.values()) else 1


if __name__ == '__main__':
    sys.exit(main())
