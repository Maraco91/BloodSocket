#!/usr/bin/env python3
# The agent on the machine under test. It starts and stops one server at a time, in a
# control group of its own, and reports CPU and memory the same way for all of them.
# Run as root by setup.sh, on a private network only: it has no password.
import glob, json, os, platform, socket, subprocess, sys, time
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
GROUP = '/sys/fs/cgroup/system.slice/bench.service/'
SERVERS = 'bloodsocket', 'bloodsocket-send', 'bloodsocket-no-ktls', 'sockudo', 'reverb', 'uwebsockets', 'socketio'
PORT, TICK = 8443, 1000 / os.sysconf('SC_CLK_TCK')
free_before = 0

def read(path):
    with open(path) as f: return f.read()

def table(path):
    return {k.rstrip(':'): int(v.split()[0]) for k, v in (line.split(None, 1) for line in read(path).splitlines())}

def cpu():
    # user nice system idle iowait irq softirq steal: idle time and steal are not work
    t = [int(x) * TICK for x in read('/proc/stat').split('\n', 1)[0].split()[1:9]]
    return {'Server': table(GROUP + 'cpu.stat')['usage_usec'] / 1000, 'Machine': sum(t[:3]) + t[5] + t[6], 'Softirq': t[6], 'Steal': t[7]}

def memory():
    stat, mib = table(GROUP + 'memory.stat'), 1048576
    rss = pss = 0
    for pid in read(GROUP + 'cgroup.procs').split():
        m = table_smaps(pid)
        rss += m['Rss']; pss += m['Pss']
    current = int(read(GROUP + 'memory.current'))
    return {k: round(v, 2) for k, v in {
        'used_MiB': (current - stat['file'] + stat['shmem']) / mib,       # without cached files
        'peak_MiB': int(read(GROUP + 'memory.peak')) / mib,
        'kernel_MiB': stat['kernel'] / mib, 'sockets_MiB': stat['sock'] / mib,
        'rss_MiB': rss / 1024, 'pss_MiB': pss / 1024,
        # What the whole machine lost since before the start: the check on the numbers above
        'machine_MiB': (free_before - table('/proc/meminfo')['MemAvailable']) / 1024}.items()}

def table_smaps(pid):
    lines = read(f'/proc/{pid}/smaps_rollup').splitlines()[1:]
    return {l.split(':')[0]: int(l.split()[1]) for l in lines if l.startswith(('Rss:', 'Pss:'))}

def listeners():
    out = subprocess.run(['ss', '-Hltn', f'sport = :{PORT}'], capture_output=True, text=True).stdout
    return len(out.splitlines())

def stop():
    subprocess.run(['systemctl', 'stop', 'bench'], capture_output=True)
    subprocess.run(['systemctl', 'reset-failed', 'bench'], capture_output=True)
    for _ in range(300):
        if not listeners() and not os.path.exists(GROUP): return
        time.sleep(.1)
    raise RuntimeError('the server does not stop')

def start(name):
    global free_before
    if name not in SERVERS: raise ValueError('unknown server')
    stop()
    time.sleep(2)
    subprocess.run(['sync']); open('/proc/sys/vm/drop_caches', 'w').write('3')
    time.sleep(1)
    free_before = table('/proc/meminfo')['MemAvailable']
    subprocess.run(['systemd-run', '--quiet', '--unit=bench', '-p', 'LimitNOFILE=1048576', '-p', 'TasksMax=infinity',
                    '-p', 'CPUAccounting=yes', '-p', 'MemoryAccounting=yes', '-p', f'EnvironmentFile={HERE}/env',
                    '-p', f'StandardOutput=file:{HERE}/server.log', '-p', f'StandardError=file:{HERE}/server.log',
                    'bash', f'{HERE}/servers.sh', name], check=True)
    want = 1 if name == 'sockudo' else os.cpu_count()       # Sockudo is one process with many threads
    for _ in range(600):
        if listeners() >= want: break
        if not os.path.exists(GROUP): raise RuntimeError('the server stopped: ' + read(f'{HERE}/server.log')[-800:])
        time.sleep(.1)
    else: raise RuntimeError(f'{listeners()} listeners of {want}: ' + read(f'{HERE}/server.log')[-800:])
    time.sleep(3)
    model = next((l.split(':')[1].strip() for l in read('/proc/cpuinfo').splitlines() if l.startswith('model name')), '')
    return {'host': socket.gethostname(), 'kernel': platform.release(), 'cpu': model, 'cpus': os.cpu_count(),
            'versions': json.loads(read(f'{HERE}/versions.json'))}

class Agent(BaseHTTPRequestHandler):
    def do_GET(self):
        url = urlparse(self.path)
        try:
            if url.path == '/certificate': body = read(f'{HERE}/cert.pem').encode()
            else:
                do = {'/cpu': cpu, '/memory': memory, '/stop': stop, '/start': lambda: start(parse_qs(url.query)['server'][0])}[url.path]
                body = json.dumps(do()).encode()
            code = 200
        except Exception as e: code, body = 500, repr(e).encode()
        self.send_response(code); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *_): pass

HTTPServer((sys.argv[1], 9100), Agent).serve_forever()
