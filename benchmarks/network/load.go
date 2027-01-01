// The load generator for the tests between machines. It asks the agent on the target,
// target.py, to start a server, opens the clients, times every event at every client and
// writes OUT.csv and OUT.json. All times come from this machine's clock. No dependencies.
// usage: load SERVER ADDRESS[,ADDRESS ...] CLIENTS EVENTS OUT
// The addresses belong to one target: each one takes at most 64,000 clients.
package main

import (
	"bufio"
	"bytes"
	"crypto/hmac"
	"crypto/md5"
	"crypto/rand"
	"crypto/sha1"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"runtime"
	"runtime/debug"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

const (
	port    = "8443"
	name    = "bench.test"
	dialers = 128
	timeout = 30 * time.Second
)

var (
	server    string
	addresses []string
	secret    string
	settings  *tls.Config
	started   = time.Now()

	arrivals []atomic.Int64 // when each client got the current event, 0 if it has not
	received atomic.Int64
	token    atomic.Value           // the number in the current event
	expected atomic.Pointer[[]byte] // the first copy that arrived: all the others must equal it
	pongs    atomic.Int64

	stopping atomic.Bool
	failures atomic.Int64
	retries  atomic.Int64
	cipher   atomic.Value
)

func now() int64 { return time.Since(started).Nanoseconds() }
func check(e error) {
	if e != nil {
		panic(e)
	}
}
func fail(e error) {
	if !stopping.Load() && failures.Add(1) <= 5 {
		fmt.Fprintln(os.Stderr, "client:", e)
	}
}

// uWebSockets.js and Socket.IO have no HTTP API: events reach them over a WebSocket.
func pusher() bool { return server != "uwebsockets" && server != "socketio" }

// ---- WebSocket frames

func send(c net.Conn, op byte, p []byte) error {
	if len(p) > 125 {
		panic("frame too long for this program")
	}
	var f [131]byte
	f[0], f[1] = 0x80|op, 0x80|byte(len(p))
	rand.Read(f[2:6])
	for i, b := range p {
		f[6+i] = b ^ f[2+i%4]
	}
	_, e := c.Write(f[:6+len(p)])
	return e
}

func receive(r *bufio.Reader, buf []byte) (op byte, p []byte, e error) {
	if _, e = io.ReadFull(r, buf[:2]); e != nil {
		return
	}
	op = buf[0] & 15
	n := int(buf[1])
	if buf[0]&0xf0 != 0x80 || n > 126 {
		return 0, nil, fmt.Errorf("unexpected frame %x", buf[:2])
	}
	if n == 126 {
		if _, e = io.ReadFull(r, buf[:2]); e != nil {
			return
		}
		n = int(binary.BigEndian.Uint16(buf))
	}
	if n > len(buf) {
		return 0, nil, fmt.Errorf("frame of %d bytes", n)
	}
	_, e = io.ReadFull(r, buf[:n])
	return op, buf[:n], e
}

// ---- Clients

// The same event for every server: the Pusher envelope, or Socket.IO's own.
func genuine(p []byte) bool {
	want := token.Load().(string)
	if server == "socketio" {
		return string(p) == `42["tick",{"v":"`+want+`"}]`
	}
	var m struct{ Event, Channel, Data string }
	return json.Unmarshal(p, &m) == nil && m.Event == "tick" && m.Channel == "bench" && m.Data == `{"v":"`+want+`"}`
}

func listen(id int, c net.Conn, r *bufio.Reader) {
	defer c.Close()
	var buf [512]byte
	for {
		op, p, e := receive(r, buf[:])
		at := now()
		switch {
		case e != nil:
		case op == 9:
			e = send(c, 10, p)
		case op == 10:
			pongs.Add(1)
		case op == 1 && server == "socketio" && string(p) == "2":
			e = send(c, 1, []byte("3"))
		case op == 1 && bytes.Contains(p, []byte(`"pusher:ping"`)):
			e = send(c, 1, []byte(`{"event":"pusher:pong"}`))
		case op == 1:
			want := expected.Load()
			if want == nil && genuine(p) {
				copied := bytes.Clone(p)
				expected.CompareAndSwap(nil, &copied)
				want = expected.Load()
			}
			if want == nil || !bytes.Equal(p, *want) {
				e = fmt.Errorf("unexpected message %q", p)
			} else if !arrivals[id].CompareAndSwap(0, at) {
				e = fmt.Errorf("the same event twice")
			} else {
				received.Add(1)
			}
		default:
			e = fmt.Errorf("unexpected opcode %d %q", op, p)
		}
		if e != nil {
			fail(e)
			return
		}
	}
}

// Opens a connection and waits for the greeting of the server.
func open(address string) (net.Conn, *bufio.Reader, error) {
	path := "/app/local?protocol=7&client=js&version=8.6.0"
	if server == "socketio" {
		path = "/socket.io/?EIO=4&transport=websocket"
	}
	raw, e := net.DialTimeout("tcp4", address+":"+port, timeout)
	if e != nil {
		return nil, nil, e
	}
	// Closing frees the port at once: the next series needs it
	raw.(*net.TCPConn).SetLinger(0)
	raw.SetDeadline(time.Now().Add(timeout))
	c := tls.Client(raw, settings)
	if e = c.Handshake(); e != nil {
		raw.Close()
		return nil, nil, e
	}
	cipher.CompareAndSwap(nil, tls.CipherSuiteName(c.ConnectionState().CipherSuite))
	r := bufio.NewReaderSize(c, 512)
	e = func() error {
		var nonce [16]byte
		rand.Read(nonce[:])
		key := base64.StdEncoding.EncodeToString(nonce[:])
		if _, e := fmt.Fprintf(c, "GET %s HTTP/1.1\r\nHost: %s:%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", path, name, port, key); e != nil {
			return e
		}
		answer, e := http.ReadResponse(r, nil)
		if e != nil {
			return e
		}
		digest := sha1.Sum([]byte(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
		if answer.StatusCode != 101 || answer.Header.Get("Sec-WebSocket-Accept") != base64.StdEncoding.EncodeToString(digest[:]) {
			return fmt.Errorf("upgrade refused: %s", answer.Status)
		}
		if server == "socketio" {
			if e = exchange(c, r, "", "0{"); e == nil {
				e = exchange(c, r, "40", "40{")
			}
		} else if pusher() {
			e = exchange(c, r, "", "pusher:connection_established")
		}
		return e
	}()
	if e != nil {
		c.Close()
		return nil, nil, e
	}
	return c, r, nil
}

// Sends a text, if there is one, and expects an answer that contains another.
func exchange(c net.Conn, r *bufio.Reader, text, answer string) error {
	if text != "" {
		if e := send(c, 1, []byte(text)); e != nil {
			return e
		}
	}
	var buf [1024]byte
	op, p, e := receive(r, buf[:])
	if e == nil && (op != 1 || !strings.Contains(string(p), answer)) {
		e = fmt.Errorf("expected %s, got %q", answer, p)
	}
	return e
}

func subscribe(id int) (net.Conn, error) {
	c, r, e := open(addresses[id%len(addresses)])
	if e != nil {
		return nil, e
	}
	switch server {
	case "socketio":
		e = exchange(c, r, `42["sub"]`, `42["ok"]`)
	case "uwebsockets":
		e = exchange(c, r, "SUB", "OK")
	default:
		e = exchange(c, r, `{"event":"pusher:subscribe","data":{"channel":"bench"}}`, "pusher_internal:subscription_succeeded")
	}
	if e != nil {
		c.Close()
		return nil, e
	}
	c.SetDeadline(time.Time{})
	go listen(id, c, r)
	return c, nil
}

func each(n, parallel int, do func(int)) {
	var all sync.WaitGroup
	for j := 0; j < min(n, parallel); j++ {
		all.Go(func() {
			for i := j; i < n; i += parallel {
				do(i)
			}
		})
	}
	all.Wait()
}

// ---- Publishing

// A signed request on a new connection, as PHP makes it.
func post(event string) {
	body := fmt.Sprintf(`{"name":"tick","channel":"bench","data":"{\"v\":\"%s\"}"}`, event)
	query := fmt.Sprintf("auth_key=local&auth_timestamp=%d&auth_version=1.0&body_md5=%x", time.Now().Unix(), md5.Sum([]byte(body)))
	mac := hmac.New(sha256.New, []byte(secret))
	fmt.Fprintf(mac, "POST\n/apps/1/events\n%s", query)
	c := http.Client{Timeout: timeout, Transport: &http.Transport{TLSClientConfig: settings, DisableKeepAlives: true}}
	answer, e := c.Post(fmt.Sprintf("https://%s:%s/apps/1/events?%s&auth_signature=%x", addresses[0], port, query, mac.Sum(nil)), "application/json", strings.NewReader(body))
	check(e)
	defer answer.Body.Close()
	text, _ := io.ReadAll(answer.Body)
	if answer.StatusCode != 200 {
		panic(fmt.Sprintf("publish: %s %s", answer.Status, text))
	}
}

// ---- The agent on the target

func ask(path string) []byte {
	c := http.Client{Timeout: 3 * time.Minute}
	answer, e := c.Get("http://" + addresses[0] + ":9100" + path)
	check(e)
	defer answer.Body.Close()
	body, e := io.ReadAll(answer.Body)
	check(e)
	if answer.StatusCode != 200 {
		panic(fmt.Sprintf("agent: %s: %s", path, body))
	}
	return body
}

type usage struct{ Server, Machine, Softirq, Steal float64 } // milliseconds of CPU

func cpu() (u usage) {
	check(json.Unmarshal(ask("/cpu"), &u))
	return
}
func own() float64 {
	var r syscall.Rusage
	check(syscall.Getrusage(syscall.RUSAGE_SELF, &r))
	return float64(r.Utime.Nano()+r.Stime.Nano()) / 1e6
}

func main() {
	if len(os.Args) != 6 {
		fmt.Fprintln(os.Stderr, "usage: load SERVER ADDRESS[,ADDRESS ...] CLIENTS EVENTS OUT")
		os.Exit(2)
	}
	server, addresses = os.Args[1], strings.Split(os.Args[2], ",")
	total, e := strconv.Atoi(os.Args[3])
	check(e)
	events, e := strconv.Atoi(os.Args[4])
	check(e)
	if secret = os.Getenv("BS_APP_SECRET"); secret == "" {
		panic("BS_APP_SECRET is missing")
	}
	out, e := os.OpenFile(os.Args[5]+".csv", os.O_CREATE|os.O_WRONLY|os.O_EXCL, 0644)
	check(e)
	defer out.Close()

	trusted := x509.NewCertPool()
	if !trusted.AppendCertsFromPEM(ask("/certificate")) {
		panic("bad certificate")
	}
	settings = &tls.Config{RootCAs: trusted, ServerName: name, MinVersion: tls.VersionTLS13, CurvePreferences: []tls.CurveID{tls.X25519}}
	// This program must not stop to collect garbage while it times an event.
	debug.SetGCPercent(-1)

	begin := time.Now()
	target := json.RawMessage(ask("/start?server=" + server))
	defer ask("/stop")
	fmt.Printf("%s started in %.1f s\n", server, time.Since(begin).Seconds())

	arrivals = make([]atomic.Int64, total)
	clients := make([]net.Conn, total)
	token.Store("")
	begin = time.Now()
	each(total, dialers, func(i int) {
		for attempt := 1; failures.Load() == 0; attempt++ {
			var e error
			if clients[i], e = subscribe(i); e == nil {
				return
			}
			if attempt == 3 {
				fail(fmt.Errorf("connection %d: %w", i, e))
				return
			}
			retries.Add(1)
			time.Sleep(time.Second)
		}
	})
	if failures.Load() != 0 {
		panic("not every client could connect")
	}
	opened := time.Since(begin).Seconds()
	fmt.Printf("%d clients in %.1f s, %d retries, %s\n", total, opened, retries.Load(), cipher.Load())
	var publisher net.Conn
	if !pusher() {
		c, r, e := open(addresses[0])
		check(e)
		c.SetDeadline(time.Time{})
		publisher = c
		go func() { // Socket.IO closes a connection that does not answer its pings
			var buf [512]byte
			for {
				_, p, e := receive(r, buf[:])
				if e == nil && string(p) == "2" {
					e = send(c, 1, []byte("3"))
				}
				if e != nil {
					fail(fmt.Errorf("publisher: %w", e))
					return
				}
			}
		}()
	}
	time.Sleep(3 * time.Second)
	runtime.GC()
	connected := json.RawMessage(ask("/memory"))

	fmt.Fprintln(out, "server,clients,event,received,p50_ms,p95_ms,p99_ms,last_ms,server_cpu_ms,machine_cpu_ms,softirq_ms,steal_ms,generator_cpu_ms")
	lasts := make([]float64, 0, events)
	times := make([]int64, total)
	for k := 0; k <= events; k++ { // event 0 is a warm-up
		event := fmt.Sprintf("%032d", k)
		for i := range arrivals {
			arrivals[i].Store(0)
		}
		received.Store(0)
		expected.Store(nil)
		token.Store(event)
		before, mine := cpu(), own()
		begin := now()
		switch server {
		case "uwebsockets":
			check(send(publisher, 1, []byte(`PUB {"event":"tick","channel":"bench","data":"{\"v\":\"`+event+`\"}"}`)))
		case "socketio":
			check(send(publisher, 1, []byte(`42["pub",{"v":"`+event+`"}]`)))
		default:
			post(event)
		}
		for received.Load() < int64(total) && failures.Load() == 0 && now()-begin < int64(timeout) {
			time.Sleep(100 * time.Microsecond)
		}
		mine, after := own()-mine, cpu()
		if failures.Load() != 0 || received.Load() != int64(total) {
			panic(fmt.Sprintf("event %d reached %d clients of %d", k, received.Load(), total))
		}
		for i := range arrivals {
			times[i] = arrivals[i].Load() - begin
		}
		sort.Slice(times, func(a, b int) bool { return times[a] < times[b] })
		at := func(p int) float64 { return float64(times[(total*p+99)/100-1]) / 1e6 }
		fmt.Fprintf(out, "%s,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.1f,%.0f,%.0f,%.0f,%.1f\n", server, total, k, total, at(50), at(95), at(99), at(100),
			after.Server-before.Server, after.Machine-before.Machine, after.Softirq-before.Softirq, after.Steal-before.Steal, mine)
		if k > 0 {
			lasts = append(lasts, at(100))
		}
		if k%10 == 0 {
			runtime.GC()
		}
		time.Sleep(250 * time.Millisecond)
	}
	busy := json.RawMessage(ask("/memory"))

	// Every connection must still be there, and answer.
	each(total, dialers, func(i int) { check(send(clients[i], 9, []byte("still there?"))) })
	for end := time.Now().Add(timeout); pongs.Load() < int64(total) && time.Now().Before(end); {
		time.Sleep(10 * time.Millisecond)
	}
	if pongs.Load() != int64(total) || failures.Load() != 0 {
		panic(fmt.Sprintf("only %d clients of %d answer at the end", pongs.Load(), total))
	}
	stopping.Store(true)
	summary, e := json.MarshalIndent(map[string]any{
		"server": server, "clients": total, "events": events, "addresses": len(addresses), "date": time.Now().UTC().Format(time.RFC3339),
		"seconds_to_connect": opened, "retries": retries.Load(), "cipher": cipher.Load(), "message": string(*expected.Load()),
		"generator_cpus": runtime.NumCPU(), "target": target, "memory_connected": connected, "memory_after_events": busy,
	}, "", "  ")
	check(e)
	check(os.WriteFile(os.Args[5]+".json", append(summary, '\n'), 0644))
	sort.Float64s(lasts)
	fmt.Printf("last client: median %.1f ms, p99 %.1f ms, all %d answer\n", lasts[len(lasts)/2], lasts[(len(lasts)*99+99)/100-1], total)
}
