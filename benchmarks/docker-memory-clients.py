# Started by docker-memory.sh. Opens verified TLS WebSocket clients on one public
# channel, publishes ten events, checks every delivery and reports the memory
# charged to the server's control group. Standard library only.
import hashlib, hmac, json, multiprocessing as mp, os, socket, ssl, struct, sys, time

TOTAL, PROCS, ROUNDS, PORT = int(sys.argv[1]), 8, 10, 8443
SECRET, GROUP = os.environ['BS_APP_SECRET'].encode(), '/proc/1/root/sys/fs/cgroup/'
tls = ssl.create_default_context(cafile='/w/cert.pem')

def memory():
    stat = dict(line.split() for line in open(GROUP + 'memory.stat'))
    # Page cache of the binaries is left out: the kernel can drop it.
    used = int(open(GROUP + 'memory.current').read()) - int(stat['file'])
    return used, int(stat['kernel'])

def connect(source='127.0.0.1'):
    s = socket.create_connection(('127.0.0.1', PORT), 30, (source, 0))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    return tls.wrap_socket(s, server_hostname='127.0.0.1')

def text_frame(message):
    body = json.dumps(message).encode()
    size = bytes([128 | len(body)]) if len(body) < 126 else b'\xfe' + struct.pack('>H', len(body))
    return b'\x81' + size + b'\0\0\0\0' + body

def read_until(s, word):
    data = b''
    while word not in data:
        part = s.recv(65536)
        if not part: raise EOFError('closed by the server')
        data += part

def clients(index, count, resume, done):
    sockets = []
    try:
        for _ in range(count):
            s = connect(f'127.0.1.{index + 1}')
            s.sendall(b'GET /app/bench?protocol=7 HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                      b'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n')
            read_until(s, b'connection_established')
            s.sendall(text_frame({'event': 'pusher:subscribe', 'data': {'channel': 'news'}}))
            read_until(s, b'subscription_succeeded')
            sockets.append(s)
        done.put(time.time()); resume.get()
        for r in range(ROUNDS):
            for s in sockets: read_until(s, b'tick-%d-' % r)
            done.put(time.time()); resume.get()
    except Exception as e:
        done.put(f'{type(e).__name__}: {e} after {len(sockets)} connections')
    resume.get()

def publish(r):
    body = json.dumps({'name': 'Tick', 'channel': 'news', 'data': f'tick-{r}-' + 'x' * 32})
    query = f'auth_key=bench&auth_timestamp={int(time.time())}&auth_version=1.0&body_md5={hashlib.md5(body.encode()).hexdigest()}'
    proof = hmac.new(SECRET, f'POST\n/apps/bench/events\n{query}'.encode(), hashlib.sha256).hexdigest()
    s = connect(); start = time.time()
    s.sendall(f'POST /apps/bench/events?{query}&auth_signature={proof} HTTP/1.1\r\nHost: localhost\r\nContent-Length: {len(body)}\r\n\r\n{body}'.encode())
    status = s.recv(4096).split(b' ')[1]; s.close()
    if status != b'200': sys.exit(f'publish answered {status.decode()}')
    return start

if __name__ == '__main__':
    for _ in range(100):
        try: connect().close(); break
        except OSError: time.sleep(.1)
    time.sleep(1)
    empty, _ = memory()
    done, resume = mp.Queue(), [mp.Queue() for _ in range(PROCS)]
    for i in range(PROCS): mp.Process(target=clients, args=(i, TOTAL // PROCS, resume[i], done), daemon=True).start()
    def wait():
        ends = [done.get(timeout=300) for _ in range(PROCS)]
        for e in ends:
            if isinstance(e, str): sys.exit(e)
        return max(ends)
    count = TOTAL // PROCS * PROCS
    wait(); time.sleep(2)
    full, kernel = memory()
    for q in resume: q.put(1)
    delays = []
    for r in range(ROUNDS):
        start = publish(r); delays.append((wait() - start) * 1000)
        for q in resume: q.put(1)
        time.sleep(.1)
    peak, limit = (open(GROUP + 'memory.' + n).read().strip() for n in ('peak', 'max'))
    limit = 'no limit' if limit == 'max' else f'limit {int(limit) / 2**20:.0f} MiB'
    print(f'{count} clients: {full / 2**20:.0f} MiB, of which kernel {kernel / 2**20:.0f} MiB; peak {int(peak) / 2**20:.0f} MiB, {limit}; '
          f'{(full - empty) / count / 1024:.2f} KiB per connection; {count * ROUNDS} deliveries verified, '
          f'last recipient after {sorted(delays)[ROUNDS // 2]:.0f} ms (median of {ROUNDS})')
