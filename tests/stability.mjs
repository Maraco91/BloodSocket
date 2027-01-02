// Regressions for overload and limits. Run all, or name them:
//   bash tests/run.sh stability flood burst descriptors room presence events
//   bash tests/run.sh stability crash frozen healthy unsigned unfinished renew restart
//   bash tests/run.sh stability atomic payload listener certificate address stop metrics slow
import WebSocket from 'ws'
import {connect as tcp} from 'node:net'
import {connect as tls} from 'node:tls'
import {request} from 'node:https'
import {once} from 'node:events'
import {copyFileSync,existsSync,mkdtempSync,readFileSync,rmSync,writeFileSync} from 'node:fs'
import {execFileSync,spawn} from 'node:child_process'
import {createHash,createHmac} from 'node:crypto'
import {setDefaultResultOrder} from 'node:dns'
import {networkInterfaces,tmpdir} from 'node:os'
import {setTimeout as delay} from 'node:timers/promises'
import {fileURLToPath} from 'node:url'
import {strict as assert} from 'node:assert'
import {createEcho} from '../laravel/stubs/resources/js/bloodsocket/client.mjs'
import {lab,port as freePort,until} from './helpers.mjs'

setDefaultResultOrder('ipv4first')
if(process.argv[2]==='--flood')await flooder(+process.argv[3],process.argv[4])

const {cfg,node,close}=await lab()
const clients=[],children=[]
const mac=s=>createHmac('sha256',cfg.secret).update(s).digest('hex')

// Request line and headers of a signed publication.
function sign(body,path='/apps/'+cfg.app+'/events',secret=mac){
  const query='auth_key='+cfg.key+'&auth_timestamp='+Math.floor(Date.now()/1000)+'&auth_version=1.0&body_md5='+createHash('md5').update(body).digest('hex')
  return 'POST '+path+'?'+query+'&auth_signature='+secret('POST\n'+path+'\n'+query)+' HTTP/1.1\r\nHost: x\r\nContent-Length: '+Buffer.byteLength(body)+'\r\n\r\n'
}
// A raw HTTPS connection. status() is the first answer, or how the socket ended.
async function raw(port){
  const socket=tls({host:'127.0.0.1',port,ca:readFileSync(process.env.BS_TLS_CERT)})
  clients.push({ws:{terminate:()=>socket.destroy()}})
  const end=new Promise(done=>{
    socket.on('data',b=>done(+String(b).split(' ')[1]))
    socket.on('error',e=>done(e.code))
    socket.on('close',()=>done('closed'))
  })
  await once(socket,'secureConnect')
  return {socket,status:()=>Promise.race([end,delay(9000,'timeout',{ref:false})])}
}
const workers=pid=>readFileSync(`/proc/${pid}/task/${pid}/children`,'utf8').trim().split(' ').map(Number)
const memory=pid=>+/VmRSS:\s+(\d+)/.exec(readFileSync(`/proc/${pid}/status`,'utf8'))[1]
// Publications without a pause until stop() is called.
function load(port){
  let on=true
  const done=Promise.all(Array.from({length:4},async()=>{while(on)if(await post(port,'Tick','news')!==200)await delay(20)}))
  return {stop:()=>{on=false;return done}}
}

function post(port,name,channel,data='{}'){
  const body=JSON.stringify({name,channel,data})
  const path='/apps/'+cfg.app+'/events'
  const query='auth_key='+cfg.key+'&auth_timestamp='+Math.floor(Date.now()/1000)+'&auth_version=1.0&body_md5='+createHash('md5').update(body).digest('hex')
  return new Promise(done=>{
    const req=request({host:'127.0.0.1',port,agent:false,method:'POST',timeout:3000,
      path:path+'?'+query+'&auth_signature='+mac('POST\n'+path+'\n'+query),
      headers:{'Content-Length':Buffer.byteLength(body)}},res=>{res.resume();done(res.statusCode)})
    req.on('timeout',()=>req.destroy(Error('timeout')))
    req.on('error',e=>done(e.message))
    req.end(body)
  })
}
// Results of n publications, never more than `parallel` in flight.
async function publish(port,n,parallel){
  const seen={}
  let left=n
  await Promise.all(Array.from({length:parallel},async()=>{
    while(left-->0){const r=await post(port,'Tick','news');seen[r]=(seen[r]??0)+1}
  }))
  return seen
}
// GET /metrics as an object, for servers started with BS_METRICS_TOKEN set to this token.
const token='test-token-of-24-letters'
const page=(port,authorization)=>fetch(`https://127.0.0.1:${port}/metrics`,{headers:authorization?{authorization}:{}})
async function numbers(port){
  const lines=(await (await page(port,'Bearer '+token)).text()).split('\n').filter(l=>l&&l[0]!=='#')
  return Object.fromEntries(lines.map(l=>[l.slice('bloodsocket_'.length,l.lastIndexOf(' ')),+l.split(' ').at(-1)]))
}
async function open(port){
  const ws=new WebSocket('wss://127.0.0.1:'+port+'/app/'+cfg.key,{origin:'https://demo.test'})
  const queue=[],waiting=[]
  const c={ws,closed:false,
    next:()=>queue.length?Promise.resolve(queue.shift()):new Promise(r=>waiting.push(r)),
    send:(event,data)=>ws.send(JSON.stringify({event,data})),
    join(channel,user){
      if(user===undefined)return c.send('pusher:subscribe',{channel,auth:cfg.key+':'+mac(c.id+':'+channel)})
      const channel_data=JSON.stringify({user_id:String(user),user_info:{name:'u'+user}})
      c.send('pusher:subscribe',{channel,channel_data,auth:cfg.key+':'+mac(c.id+':'+channel+':'+channel_data)})
    }}
  clients.push(c)
  ws.on('message',b=>{const m=JSON.parse(b);waiting.length?waiting.shift()(m):queue.push(m)})
  ws.on('error',()=>{})
  ws.on('close',code=>{c.closed=true;c.code=code;while(waiting.length)waiting.shift()({event:'closed'})})
  c.id=JSON.parse((await c.next()).data).socket_id
  return c
}
// First answer to a subscription, skipping the other members' presence events.
async function answer(c){
  for(;;){
    const {event}=await c.next()
    if(event!=='pusher_internal:member_added'&&event!=='pusher_internal:member_removed')return event
  }
}
// Laravel Echo with Pusher JS, signed here in place of a Laravel backend.
function official(port,user){
  const echo=createEcho({key:cfg.key,host:'localhost',port,withoutInterceptors:true,authorization:{
    customHandler({socketId,channelName},done){
      const channel_data=JSON.stringify({user_id:user,user_info:{id:user}})
      done(null,channelName.startsWith('presence-')
        ?{channel_data,auth:cfg.key+':'+mac(socketId+':'+channelName+':'+channel_data)}
        :{auth:cfg.key+':'+mac(socketId+':'+channelName)})
    }}})
  clients.push({ws:{terminate:()=>echo.disconnect()}})
  return echo
}
async function flooder(port,key){
  const socket=tls({host:'127.0.0.1',port,ca:readFileSync(process.env.BS_TLS_CERT)})
  socket.on('error',()=>process.exit())
  await once(socket,'secureConnect')
  socket.write('GET /app/'+key+' HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n')
  await once(socket,'data')
  socket.resume()
  const text=Buffer.from('{"event":"pusher:pong","data":{}}')
  const frame=Buffer.concat([Buffer.from([0x81,0x80|text.length,0,0,0,0]),text])
  const block=Buffer.concat(Array(6000).fill(frame))
  console.log('READY')
  for(;;)if(!socket.write(block))await once(socket,'drain')
}

const tests={
  // One client writing as fast as it can must not stop anybody else.
  async flood(){
    const {tls:port,stop}=await node(4)
    const child=spawn(process.execPath,[fileURLToPath(import.meta.url),'--flood',port,cfg.key],{stdio:['ignore','pipe','inherit']})
    children.push(child)
    await once(child.stdout,'data')
    await delay(500)
    const seen=await publish(port,400,20)
    assert.deepEqual(seen,{200:400})
    const peers=await Promise.all(Array.from({length:16},()=>open(port)))
    const start=performance.now()
    await Promise.all(peers.map(async c=>{c.send('pusher:ping',{});assert.equal((await c.next()).event,'pusher:pong')}))
    const ms=performance.now()-start
    assert(ms<1000,'slow ping '+ms)
    assert.equal(child.exitCode,null,'the flood ended early')
    child.kill()
    await stop()
    return '400 publications and 16 pings next to a flooding client'
  },
  // A new server has never touched its ring. The first publications count too.
  async burst(){
    for(let i=0;i<4;i++){
      const {tls:port,stop}=await node(4)
      assert.deepEqual(await publish(port,96,32),{200:96})
      await stop()
    }
    const {tls:port,stop}=await node(4)
    const members=await Promise.all(Array.from({length:400},()=>open(port)))
    members.forEach((c,i)=>c.join('presence-room.'+i%40,i))
    const seen={}
    for(const event of await Promise.all(members.map(answer)))seen[event]=(seen[event]??0)+1
    assert.deepEqual(seen,{'pusher_internal:subscription_succeeded':400})
    await stop()
    return '4 x 96 publications on a new server, 400 presence joins at once'
  },
  // Without free descriptors the server waits, then accepts again.
  async descriptors(){
    const {tls:port,pid,stop}=await node(1,{BS_NOFILE:'64'})
    const worker=readFileSync(`/proc/${pid}/task/${pid}/children`,'utf8').trim()
    const cpu=()=>{const f=readFileSync(`/proc/${worker}/stat`,'utf8').split(') ')[1].split(' ');return (+f[11]+ +f[12])*10}
    const sockets=Array.from({length:100},()=>tcp(port,'127.0.0.1').on('error',()=>{}))
    await delay(700)
    const before=cpu()
    await delay(2000)
    const used=cpu()-before
    assert(used<200,`${used} ms of CPU in 2 s without traffic`)
    for(const s of sockets)s.destroy()
    let status
    for(let i=0;i<20&&status!==200;i++){status=await post(port,'Tick','news');await delay(100)}
    assert.equal(status,200)
    await stop()
    return `idle at the descriptor limit (${used} ms of CPU in 2 s), accepts again afterwards`
  },
  // Member 101 loses that room only. The official client gets .error().
  async room(){
    const {tls:port,stop}=await node(4)
    const members=await Promise.all(Array.from({length:100},()=>open(port)))
    members.forEach((c,i)=>c.join('presence-room.1',i))
    for(const c of members)assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
    const echo=official(port,'late')
    const ready=[],orders=[],errors=[],here=[]
    echo.private('orders.7').subscribed(()=>ready.push(1)).listen('.Ready',e=>orders.push(e.id))
    await until(()=>ready.length===1)
    const id=echo.socketId()
    echo.join('room.1').here(x=>here.push(x)).error(e=>errors.push(e))
    await until(()=>errors.length===1)
    assert.equal(errors[0].type,'LimitReached')
    assert.equal(here.length,0)
    assert.equal(await post(port,'Ready','private-orders.7','{"id":271}'),200)
    await until(()=>orders.length===1)
    assert.equal(echo.socketId(),id)
    assert.equal(echo.connector.pusher.connection.state,'connected')
    // The refused join leaves no trace: a free seat works on the same socket.
    // Checked without Echo, since Pusher JS retries only after a reconnect.
    const late=await open(port)
    late.join('presence-room.1','later')
    assert.equal(await answer(late),'pusher:subscription_error')
    members[0].ws.terminate()
    await delay(300)
    late.join('presence-room.1','later')
    assert.equal(await answer(late),'pusher_internal:subscription_succeeded')
    await stop()
    return 'full room refused through Echo .error(), the socket keeps its private channel and can join later'
  },
  // Joins and leaves share one queue: quick changes must end in the right state.
  async presence(){
    const {tls:port,stop}=await node(4)
    const joins=[],leaves=[],here=[],whispers=[]
    official(port,'a').join('room.7').here(x=>here.push(x)).joining(x=>joins.push(x.id)).leaving(x=>leaves.push(x.id))
      .listenForWhisper('typing',x=>whispers.push(x.text))
    await until(()=>here.length===1)
    const b=official(port,'b'),tab=official(port,'b'),ready=[]
    const room=b.join('room.7').here(()=>ready.push(1))
    tab.join('room.7').here(()=>ready.push(2))
    await until(()=>ready.length===2&&joins.length===1)
    room.whisper('typing',{text:'hello'})
    await until(()=>whispers.length===1)
    tab.leave('room.7')
    await delay(200)
    assert.deepEqual(leaves,[])
    b.leave('room.7')
    await until(()=>leaves.length===1)
    assert.deepEqual([joins,leaves],[['b'],['b']])
    const c=await open(port)
    for(let i=0;i<50;i++){
      c.join('presence-room.7','c')
      assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      if(i<49)c.send('pusher:unsubscribe',{channel:'presence-room.7'})
    }
    await until(()=>joins.length===51&&leaves.length===50)
    await stop()
    return 'joining, leaving, two tabs, whisper, 50 quick joins and leaves in order'
  },
  async events(){
    const {tls:port,stop}=await node(2)
    const c=await open(port)
    c.send('pusher:subscribe',{channel:'news'})
    assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
    for(const name of ['order.created','order:created','order/created','Order created "è"','App\\Events\\OrderReady']){
      assert.equal(await post(port,name,'news'),200,name)
      assert.equal((await c.next()).event,name)
    }
    for(const name of ['','pusher:error','pusher_internal:member_added','a\nb','x'.repeat(201)])assert.equal(await post(port,name,'news'),422,name)
    await stop()
    return 'free event names, reserved prefixes refused'
  },
  // One dead worker ends the group at once, and the supervisor reports it.
  async crash(){
    const {tls:port,pid,process:p}=await node(4)
    const traffic=load(port),kids=workers(pid),start=performance.now()
    process.kill(kids[1],'SIGKILL')
    await until(()=>p.exitCode!==null,3000)
    const ms=performance.now()-start
    await traffic.stop()
    assert.equal(p.exitCode,1)
    assert.deepEqual(kids.filter(k=>existsSync('/proc/'+k)),[])
    return `killed worker, group gone after ${Math.round(ms)} ms`
  },
  // A stopped worker neither exits nor obeys SIGTERM. The group must go anyway.
  async frozen(){
    const {tls:port,pid,process:p}=await node(4)
    const traffic=load(port),kids=workers(pid),start=performance.now()
    process.kill(kids[1],'SIGSTOP')
    try{await until(()=>p.exitCode!==null,10000)}
    finally{if(p.exitCode===null)process.kill(kids[1],'SIGKILL')}
    const ms=performance.now()-start
    await traffic.stop()
    assert.equal(p.exitCode,1)
    assert.deepEqual(kids.filter(k=>existsSync('/proc/'+k)),[])
    // The same with a normal stop request.
    const other=await node(4),frozen=workers(other.pid)[2],asked=performance.now()
    process.kill(frozen,'SIGSTOP')
    try{await other.stop()}finally{if(existsSync('/proc/'+frozen))process.kill(frozen,'SIGKILL')}
    return `stopped worker under load, group gone after ${(ms/1000).toFixed(1)} s, SIGTERM obeyed in ${((performance.now()-asked)/1000).toFixed(1)} s`
  },
  // The strictest watchdog spares a server that is idle, then flooded.
  async healthy(){
    const {tls:port,process:p,stop}=await node(4,{BS_WATCHDOG:'2'})
    await delay(6000)
    const traffic=load(port)
    const child=spawn(process.execPath,[fileURLToPath(import.meta.url),'--flood',port,cfg.key],{stdio:['ignore','pipe','inherit']})
    children.push(child)
    await delay(6000)
    await traffic.stop()
    assert.equal(p.exitCode,null)
    await stop()
    return '6 s idle and 6 s under load with a 2 s watchdog'
  },
  // Without a valid signature the body never takes memory.
  async unsigned(){
    const {tls:port,pid,stop}=await node(1)
    const worker=workers(pid)[0],size=163840,n=200
    const forged=()=>'0'.repeat(64)
    const idle=await Promise.all(Array.from({length:n},()=>raw(port)))
    const before=memory(worker)
    for(const c of idle)c.socket.write(sign('x'.repeat(size),undefined,forged)+'x'.repeat(size-1))
    await delay(1500)
    const each=(memory(worker)-before)/n
    assert(each<32,`${each.toFixed(0)} KiB for each unsigned body`)
    for(const c of idle)c.socket.write('x')
    for(const c of idle)assert.equal(await c.status(),401)
    // Signed bodies still work, also in pieces, and only with the right MD5.
    const events={batch:Array.from({length:10},(_,i)=>({name:'E'+i,channel:'news',data:'y'.repeat(7000)}))}
    const body=JSON.stringify(events),path='/apps/'+cfg.app+'/batch_events'
    for(const [text,status] of [[body,200],[body.slice(0,-1)+' ',401]]){
      const c=await raw(port)
      c.socket.write(sign(body,path))
      for(let i=0;i<text.length;i+=20000){c.socket.write(text.slice(i,i+20000));await delay(30)}
      assert.equal(await c.status(),status)
    }
    const c=await raw(port)
    c.socket.write(sign('{}','/apps/other/events')+'{}')
    assert.equal(await c.status(),404)
    await stop()
    return `${n} unsigned bodies of 160 KiB take ${each.toFixed(1)} KiB each and get 401, a signed 70 KB batch passes`
  },
  // Connections that never finish give way. A storm of real clients does not.
  async unfinished(){
    const {tls:port,pid,stop}=await node(1,{BS_PENDING:'64',BS_METRICS_TOKEN:token})
    const silent=Array.from({length:400},()=>tcp(port,'127.0.0.1').on('error',()=>{}))
    await delay(300)
    const body=JSON.stringify({name:'Slow',channel:'news',data:'{}'}),start=performance.now()
    await open(port)
    const waited=performance.now()-start
    assert(waited<25000,'waited '+waited)
    for(const s of silent)s.destroy()
    await delay(300)
    // The signed upload is the oldest one and must survive the storm.
    const slow=await raw(port)
    slow.socket.write(sign(body))
    await delay(4000)
    const storm=await Promise.all(Array.from({length:300},()=>open(port)))
    assert(storm.every(c=>!c.closed))
    slow.socket.write(body)
    assert.equal(await slow.status(),200)
    assert((await numbers(port))['refused_connections_total{reason="pending"}']>=400-64)
    await stop()
    return `new client in after ${(waited/1000).toFixed(1)} s behind 400 silent connections and 64 places, 300 real clients at once, slow signed upload kept`
  },
  // A worn TLS key ends with code 4200, at a different moment for each client.
  async renew(){
    const {tls:port,stop}=await node(2,{BS_RECORDS:'1000'})
    const channels=Array.from({length:50},(_,i)=>'private-c'+i)
    const group=await Promise.all(Array.from({length:6},()=>open(port)))
    if(!+/TlsCurrTxSw\s+(\d+)/.exec(readFileSync('/proc/net/tls_stat','utf8'))[1]){await stop();return 'SKIPPED, this system has no kTLS'}
    for(const c of group){
      for(const channel of channels)c.join(channel)
      for(const _ of channels)assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      c.got=[]
      c.ws.on('message',b=>c.got.push(JSON.parse(b).data))
    }
    const echo=official(port,'a'),orders=[]
    echo.private('orders.7').listen('.Ready',e=>orders.push(e.id))
    await until(()=>echo.socketId())
    const first=echo.socketId(),path='/apps/'+cfg.app+'/events'
    for(let i=0;i<44;i++){
      const body=JSON.stringify({name:'T',channels,data:String(i)})
      let status
      do{const c=await raw(port);c.socket.write(sign(body)+body);status=await c.status();if(status!==200)await delay(5)}while(status!==200)
    }
    await until(()=>group.every(c=>c.closed))
    for(const c of group){
      assert.equal(c.code,4200)
      assert(c.got.length>=940&&c.got.length<=2000,'closed after '+c.got.length)
      c.got.forEach((d,k)=>assert.equal(+d,Math.floor(k/50)))
    }
    const counts=group.map(c=>c.got.length)
    assert(new Set(counts).size>1,'all closed together')
    // Pusher JS treats 4200 as "reconnect now" and Echo subscribes again.
    for(let i=0;echo.socketId()===first||!echo.socketId();i++){
      assert(i<2200,'Echo was never asked to reconnect')
      await post(port,'Ready','private-orders.7',JSON.stringify({id:i}))
    }
    await delay(500)
    assert.equal(await post(port,'Ready','private-orders.7','{"id":"after"}'),200)
    await until(()=>orders.at(-1)==='after')
    await stop()
    return `closed with 4200 after ${Math.min(...counts)}-${Math.max(...counts)} ordered messages, Echo came back by itself`
  },
  // Pusher JS sends no pings while events arrive, so a client that only listens is
  // silent for good. It must stay, and one that answers nothing must leave its room.
  async listener(){
    const {tls:port,stop}=await node(2,{BS_SILENCE:'30',BS_METRICS_TOKEN:token})
    const echo=official(port,'a'),heard=[],here=[],left=[],talker=await open(port),dead=await open(port)
    let ready=false,n=0
    echo.private('orders.7').listenForWhisper('tick',x=>heard.push(x.n)).subscribed(()=>{ready=true})
    talker.join('private-orders.7')
    assert.equal(await answer(talker),'pusher_internal:subscription_succeeded')
    dead.join('presence-room.7','ghost')
    assert.equal(await answer(dead),'pusher_internal:subscription_succeeded')
    const start=performance.now(),elapsed=()=>(performance.now()-start)/1000
    dead.ws.pause()
    echo.join('room.7').here(x=>here.push(...x.map(u=>u.id??u.name))).leaving(u=>left.push([u.id??u.name,elapsed()]))
    await until(()=>ready&&here.length)
    assert.deepEqual(here.sort(),['a','ughost'])
    // These came together and say nothing. The server asks all of them, but not at once.
    const asked=[],silent=await Promise.all(Array.from({length:200},()=>open(port)))
    for(const c of silent)c.ws.once('ping',()=>asked.push(performance.now()))
    const first=echo.socketId()
    while(elapsed()<40){
      talker.ws.send(JSON.stringify({event:'client-tick',channel:'private-orders.7',data:{n:n++}}))
      await delay(250)
      assert.equal(echo.socketId(),first,`listener disconnected after ${elapsed().toFixed(1)} s`)
    }
    await until(()=>heard.length===n)
    assert.deepEqual(heard,Array.from({length:n},(_,i)=>i))
    assert.equal(left.length,1,'who left the room: '+JSON.stringify(left))
    assert.equal((await numbers(port))['dropped_clients_total{reason="silent"}'],1)
    const [who,when]=left[0]
    assert(who==='ughost'&&when>29&&when<38,`${who} left after ${when.toFixed(1)} s`)
    assert(asked.length===200&&silent.every(c=>!c.closed),`${asked.length} of 200 silent clients got a ping`)
    const burst=Math.max(...asked.map(t=>asked.filter(u=>u>=t&&u<t+300).length))
    assert(burst<70,`${burst} of 200 pings at once`)
    await stop()
    return `${n} events in a row to a client that only listens, and a dead one out of the room after ${when.toFixed(1)} s of 30, at most ${burst} of 200 pings at once`
  },
  // A stop on request loses nothing that was accepted. Every client gets each event whose
  // publication got a 200, then code 1001, and not all of them in the same instant.
  async stop(){
    const {tls:port,process:p}=await node(4),members=await Promise.all(Array.from({length:200},()=>open(port)))
    for(const c of members){
      c.join('private-orders.7')
      assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      c.got=new Set()
      c.ws.on('message',b=>c.got.add(JSON.parse(b).event)).on('close',()=>{c.left=performance.now()})
    }
    const accepted=[]
    let n=0,on=true
    const traffic=Promise.all(Array.from({length:16},async()=>{while(on){const name='E'+n++;if(await post(port,name,'private-orders.7')===200)accepted.push(name);else await delay(5)}}))
    await delay(500)
    const asked=performance.now()
    p.kill('SIGTERM')
    await until(()=>p.exitCode!==null,5000)
    const took=(performance.now()-asked)/1000
    on=false
    await traffic
    assert.equal(p.exitCode,0)
    await until(()=>members.every(c=>c.closed))
    for(const c of members){
      assert.equal(c.code,1001)
      for(const name of accepted)assert(c.got.has(name),name+' was accepted and not delivered')
    }
    const left=members.map(c=>c.left-asked).sort((a,b)=>a-b),spread=left.at(-1)-left[0]
    assert(spread>500,`all gone in ${Math.round(spread)} ms`)
    assert(took<3,`took ${took.toFixed(1)} s`)
    return `${accepted.length} accepted events delivered to ${members.length} clients, which left over ${(spread/1000).toFixed(1)} s, exit after ${took.toFixed(1)} s`
  },
  // A client that stops reading loses its connection, and the one next to it loses
  // nothing. The numbers of /metrics say what happened, to whoever has the token.
  async metrics(){
    const off=await node(1)
    assert.equal((await page(off.tls,'Bearer ')).status,404)
    await off.stop()
    const {tls:port,stop}=await node(4,{BS_METRICS_TOKEN:token})
    for(const wrong of [undefined,'Bearer','Bearer '+token.slice(1)+'x','Bearer '+token+'x'])assert.equal((await page(port,wrong)).status,401)
    const fast=await open(port),slow=await open(port)
    for(const c of [fast,slow]){
      c.join('private-orders.7')
      assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      c.got=[]
      c.ws.on('message',b=>c.got.push(JSON.parse(b).event))
    }
    assert.equal(await post(port,'pusher:no','news'),422)
    await assert.rejects(once(new WebSocket('wss://127.0.0.1:'+port+'/app/'+cfg.key,{origin:'https://other.invalid'}),'open'))
    assert.equal((await numbers(port)).connections,2)
    slow.ws.pause()
    let n=0,batches=0,now
    do{
      for(let i=0;i<10;i++){
        const body=JSON.stringify({batch:Array.from({length:10},()=>({name:'E'+n++,channel:'private-orders.7',data:'z'.repeat(10000)}))}),c=await raw(port)
        c.socket.write(sign(body,'/apps/'+cfg.app+'/batch_events')+body)
        assert.equal(await c.status(),200)
        batches++
      }
      now=await numbers(port)
      assert(n<10000,'the slow client is still connected')
    }while(!now['dropped_clients_total{reason="slow"}'])
    const all=Array.from({length:n},(_,i)=>'E'+i)
    await until(()=>fast.got.length===n)
    assert.deepEqual(fast.got,all)
    now=await numbers(port)
    assert.equal(now.connections,1)
    assert.equal(now['refused_connections_total{reason="origin"}'],1)
    assert.equal(now['dropped_clients_total{reason="slow"}'],1)
    assert.equal(now['dropped_clients_total{reason="silent"}'],0)
    assert.equal(now['publications_total{status="200"}'],batches)
    assert.equal(now['publications_total{status="422"}'],1)
    const written=now['sends_total{result="written"}'],queued=now['sends_total{result="queued"}']
    assert(queued>0&&written+queued>n&&written+queued<2*n,`${written} written and ${queued} queued of ${n} events`)
    // What did reach the slow client has no holes either.
    slow.ws.resume()
    await until(()=>slow.closed)
    assert(slow.got.length>0&&slow.got.length<n)
    assert.deepEqual(slow.got,all.slice(0,slow.got.length))
    await stop()
    return `${n} events of 10 KB in order to a fast client, its slow neighbour out after ${slow.got.length}, ${written} sends written and ${queued} queued`
  },
  // A paused client that queues bytes below the 128 KiB drop cap must keep strict
  // FIFO order while new events arrive (ready[] stays clear) and drain to completion
  // on resume without sending anything back (Watch.Writable resumes the partial write).
  async slow(){
    const {tls:port,stop}=await node(1,{BS_METRICS_TOKEN:token})
    const fast=await open(port),slow=await open(port)
    for(const c of [fast,slow]){
      c.join('private-orders.7')
      assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      c.got=[]
      c.ws.on('message',b=>c.got.push(JSON.parse(b).event))
    }
    slow.ws._socket.pause()
    slow.ws.pause()
    let n=0,queued=0
    while(queued<2){
      const body=JSON.stringify({name:'E'+n++,channel:'private-orders.7',data:'q'.repeat(10000)}),c=await raw(port)
      c.socket.write(sign(body)+body)
      assert.equal(await c.status(),200)
      if(n%8===0){
        queued=(await numbers(port))['sends_total{result="queued"}']
        assert(n<4000,'slow client never queued')
      }
    }
    // Client is backpressured with non-empty p.tx but below the 128 KiB drop cap.
    // Publish more events that must queue behind p.tx rather than bypass via bs_send_batch.
    for(let i=0;i<5;i++){
      assert.equal(await post(port,'E'+n++,'private-orders.7','r'.repeat(2000)),200)
    }
    const beforeResume=await numbers(port)
    assert.equal(beforeResume['dropped_clients_total{reason="slow"}'],0,'dropped before resume')
    assert(beforeResume['sends_total{result="queued"}']>=queued+5,'later events bypassed p.tx queue')
    // Resume reading ONLY (do not send any frame from client) so Watch.Writable must drive drain.
    slow.ws._socket.resume()
    slow.ws.resume()
    const all=Array.from({length:n},(_,i)=>'E'+i)
    await until(()=>fast.got.length===n&&slow.got.length===n,8000)
    assert.equal(slow.closed,false,'slow client closed on resume')
    assert.deepEqual(slow.got,all)
    // After draining, ready[] and Watch.Readable must recover cleanly for subsequent events and pings.
    for(let i=0;i<5;i++)assert.equal(await post(port,'E'+n++,'private-orders.7','{}'),200)
    const after=Array.from({length:n},(_,i)=>'E'+i)
    await until(()=>slow.got.length===n,5000)
    assert.deepEqual(slow.got,after)
    slow.send('pusher:ping',{})
    await until(()=>slow.got.includes('pusher:pong'),5000)
    assert.equal((await numbers(port))['dropped_clients_total{reason="slow"}'],0)
    // Phase 2: pause again and push > 160 KiB beyond backpressure; ready[] must stay 0
    // while p.tx is non-empty so push_frame enforces the 128 KiB cap instead of bypassing via bs_send_batch.
    slow.ws._socket.pause()
    slow.ws.pause()
    const baseQueued=(await numbers(port))['sends_total{result="queued"}']
    let over=0,dropped=0
    while(over<4000&&!dropped){
      const body=JSON.stringify({batch:Array.from({length:10},()=>({name:'D'+over++,channel:'private-orders.7',data:'x'.repeat(10000)}))}),c=await raw(port)
      c.socket.write(sign(body,'/apps/'+cfg.app+'/batch_events')+body)
      assert.equal(await c.status(),200)
      const cur=await numbers(port)
      dropped=cur['dropped_clients_total{reason="slow"}']
      if(cur['sends_total{result="queued"}']-baseQueued>24)assert.equal(dropped,1,'queued past 128 KiB without dropping slow client')
    }
    assert.equal(dropped,1,'slow client was never dropped past 128 KiB')
    await stop()
    return `${n} ordered events drained on resume (${beforeResume['sends_total{result="queued"}']} queued), then dropped cleanly past 128 KiB`
  },
  // BS_PER_IP counts an address over all the workers, and gives a place back when a
  // connection ends. This computer never counts: the app or a proxy may be on it.
  async address(){
    const host=Object.values(networkInterfaces()).flat().find(a=>a.family==='IPv4'&&!a.internal)?.address
    if(!host)return 'SKIPPED, no address besides this computer'
    const {tls:port,log,stop}=await node(4,{BS_HOST:'0.0.0.0',BS_PER_IP:'20',BS_METRICS_TOKEN:token})
    const come=host=>new Promise(done=>{
      const socket=tls({host,port,servername:'localhost',ca:readFileSync(process.env.BS_TLS_CERT)})
      clients.push({ws:{terminate:()=>socket.destroy()}})
      socket.on('error',()=>{}).on('close',()=>done()).on('secureConnect',()=>done(socket))
    })
    const enter=async n=>{const inside=[];for(let i=0;i<n;i++)inside.push(await come(host));return inside.filter(Boolean)}
    const first=await enter(40)
    assert.equal(first.length,20)
    assert.equal((await Promise.all(Array.from({length:40},()=>come('127.0.0.1')))).filter(Boolean).length,40)
    for(const socket of first.slice(0,7))socket.destroy()
    await delay(300)
    assert.equal((await enter(12)).length,7)
    assert.equal((await numbers(port))['refused_connections_total{reason="per_ip"}'],20+5)
    await stop()
    assert(log().includes(`connection refused: ${host} already has 20, see BS_PER_IP\n`))
    return '20 connections of 40 from one address, 7 places given back and taken again, no limit for this computer'
  },
  // A renewed certificate serves new connections without a restart, and nobody is
  // disconnected. Files that do not work, or not together, leave the old one in use.
  async certificate(){
    const dir=mkdtempSync(tmpdir()+'/bloodsocket-'),cert=dir+'/cert.pem',key=dir+'/key.pem'
    const {BS_TLS_CERT:ca,BS_TLS_KEY:caKey}=process.env
    try{
      copyFileSync(ca,cert);copyFileSync(caKey,key)
      execFileSync('openssl',['req','-x509','-newkey','ec','-pkeyopt','ec_paramgen_curve:prime256v1','-nodes','-days','1',
        '-subj','/CN=renewed','-addext','subjectAltName=IP:127.0.0.1,DNS:localhost','-CA',ca,'-CAkey',caKey,
        '-keyout',dir+'/new.key','-out',dir+'/new.pem'],{stdio:'ignore'})
      const {tls:port,log,stop}=await node(4,{BS_TLS_CERT:cert,BS_TLS_KEY:key})
      // The names on the certificates that 32 new connections get, from all the workers.
      const served=async()=>[...new Set(await Promise.all(Array.from({length:32},async()=>{
        const {socket}=await raw(port),name=socket.getPeerCertificate().subject.CN
        socket.destroy()
        return name
      })))].sort().join()
      const members=await Promise.all(Array.from({length:12},()=>open(port)))
      for(const c of members){c.join('private-orders.7');assert.equal(await answer(c),'pusher_internal:subscription_succeeded')}
      copyFileSync(dir+'/new.pem',cert)
      await delay(4000)
      assert.equal(await served(),'localhost','after the certificate without its key')
      copyFileSync(dir+'/new.key',key)
      const start=performance.now()
      while(await served()!=='renewed'){assert(performance.now()-start<10000,'still the old certificate after 10 s');await delay(100)}
      const took=(performance.now()-start)/1000
      writeFileSync(cert,'not a certificate');rmSync(key)
      await delay(4000)
      assert.equal(await served(),'renewed','after files that do not work')
      assert.equal(await post(port,'Ready','private-orders.7','{"id":1}'),200)
      for(const c of members)assert.equal((await c.next()).event,'Ready')
      assert(members.every(c=>!c.closed),'a client was disconnected')
      await stop()
      assert.deepEqual(log().match(/^(new )?certificate re\w+/gm),['new certificate refused','certificate renewed','new certificate refused'])
      return `new certificate in use after ${took.toFixed(1)} s, wrong files ignored, ${members.length} clients still connected`
    }finally{rmSync(dir,{recursive:true})}
  },
  // A publication reaches all its channels or none. One worker is paused while
  // the others publish, so the ring does fill up: each POST must answer 200 with
  // every delivery done, or 503 with nothing delivered.
  async atomic(){
    const {tls:port,pid,process:p,stop}=await node(4),kids=workers(pid)
    const channels=Array.from({length:100},(_,i)=>'private-c'+i),members=[]
    for(let k=0;k<4;k++){
      const c=await open(port),mine=channels.slice((k%2)*50,(k%2)*50+50)
      for(const channel of mine)c.join(channel)
      for(const _ of mine)assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      c.got={}
      c.ws.on('message',b=>{const e=JSON.parse(b).event;c.got[e]=(c.got[e]??0)+1})
      members.push(c)
    }
    const app='/apps/'+cfg.app,codes={200:0,503:0}
    const wide=name=>['/events',JSON.stringify({name,channels,data:'x'})]
    const batch=(name,size)=>['/batch_events',JSON.stringify({batch:Array.from({length:10},(_,k)=>({name,channel:channels[k*10],data:'y'.repeat(size)}))})]
    for(let round=0;round<8;round++){
      const sent=await Promise.all(Array.from({length:48},async(_,i)=>{
        const name=`r${round}.${i}`,[path,body]=i%3?wide(name):batch(name,i%2?9000:7000)
        return {name,full:i%3?200:20,text:sign(body,app+path)+body,c:await raw(port)}
      }))
      process.kill(kids[round%4],'SIGSTOP')
      try{for(const x of sent)x.c.socket.write(x.text);await delay(150)}finally{process.kill(kids[round%4],'SIGCONT')}
      const count=x=>members.reduce((n,c)=>n+(c.got[x.name]??0),0)
      for(const x of sent){
        x.status=await x.c.status()
        assert(x.status in codes,x.name+' answered '+x.status)
        codes[x.status]++
        x.want=x.status===200?x.full:0
      }
      for(let i=0;i<150&&sent.some(x=>count(x)<x.want);i++)await delay(20)
      await delay(50)
      assert(members.every(c=>!c.closed),'the server closed a subscriber')
      for(const x of sent)assert.equal(count(x),x.want,`${x.name} answered ${x.status}, deliveries`)
    }
    assert(codes[200]&&codes[503],'the ring was never full: '+JSON.stringify(codes))
    assert.equal(p.exitCode,null)
    await stop()
    return `384 publications to 100 channels or in batches, one worker paused: ${codes[200]} delivered whole, ${codes[503]} refused whole`
  },
  // 10 KB of data, as in Pusher, however many bytes its escapes take.
  async payload(){
    const {tls:port,stop}=await node(4)
    const members=await Promise.all(Array.from({length:12},()=>open(port)))
    for(const c of members){c.join('private-orders.7');assert.equal(await answer(c),'pusher_internal:subscription_succeeded')}
    const order=n=>JSON.stringify({items:Array.from({length:n},(_,i)=>({id:i,sku:'SKU-'+i,state:'ready "è"'}))})
    let n=1
    while(Buffer.byteLength(order(n+1))<=10240)n++
    const fill=s=>s+' '.repeat(10240-Buffer.byteLength(s))
    const texts=['{}',fill(order(n)),'"'.repeat(10240),'\u0001'.repeat(10240),'è'.repeat(5120),'z'.repeat(7000),order(3)]
    for(let i=0;i<60;i++){
      const data=texts[i%texts.length]
      let status
      while((status=await post(port,'E'+i,'private-orders.7',data))===503)await delay(5)
      assert.equal(status,200)
    }
    for(const c of members)for(let i=0;i<60;i++){
      const m=await c.next()
      assert.equal(m.event,'E'+i)
      assert(m.data===texts[i%texts.length],'data changed in event '+i)
    }
    assert.equal(await post(port,'E','private-orders.7','z'.repeat(10241)),413)
    // The largest publication there is, with an empty socket_id: nobody to skip.
    const channels=Array.from({length:100},(_,i)=>('private-'+i+'-').padEnd(164,'c')),name='"'.repeat(200),far=await open(port)
    far.join(channels[99])
    assert.equal(await answer(far),'pusher_internal:subscription_succeeded')
    const body=JSON.stringify({name,channels,data:'\u0001'.repeat(10240),socket_id:''}),request=await raw(port)
    request.socket.write(sign(body)+body)
    assert.equal(await request.status(),200)
    const largest=await far.next()
    assert(largest.event===name&&largest.channel===channels[99]&&largest.data==='\u0001'.repeat(10240))
    // Whispers follow the same limit.
    members[0].ws.send(JSON.stringify({event:'client-typing',channel:'private-orders.7',data:{text:'w'.repeat(10000)}}))
    const m=await members[1].next()
    assert.equal(m.event,'client-typing')
    assert.equal(JSON.parse(m.data).text.length,10000)
    await stop()
    return `60 events up to 10240 bytes intact for ${members.length} clients, 61 KB once escaped, 10241 bytes get 413`
  },
  // Acceptance: with the restart settings of the real unit, the service returns
  // by itself after a frozen and after a killed worker, and after "systemctl restart".
  async restart(){
    try{execFileSync('systemctl',['--user','show-environment'],{stdio:'ignore'})}catch{return 'SKIPPED, no systemd user session'}
    const root=fileURLToPath(new URL('..',import.meta.url)),port=await freePort(),unit='bloodsocket-test-'+process.pid
    const keys=/^(Restart\w*|KillMode|TimeoutStopSec|LimitNOFILE)=/
    const settings=readFileSync(root+'deploy/bloodsocket.service','utf8').split('\n').filter(l=>keys.test(l))
    assert(settings.includes('Restart=always'))
    const env={...process.env,BS_APP_ID:cfg.app,BS_APP_KEY:cfg.key,BS_APP_SECRET:cfg.secret,BS_HOST:'127.0.0.1',
      BS_PUBLIC:'news',BS_ORIGINS:'https://demo.test',BS_PORT:String(port),BS_WORKERS:'4'}
    const names=Object.keys(env).filter(k=>k.startsWith('BS_'))
    execFileSync('systemd-run',['--user','--quiet','--collect','--unit='+unit,'-p','WorkingDirectory='+root.replace(/\/$/,''),
      ...settings.flatMap(s=>['-p',s]),...names.map(k=>'--setenv='+k),'bash','bin/start.sh'],{env,stdio:'inherit'})
    const main=()=>+execFileSync('systemctl',['--user','show','-P','MainPID',unit])
    const up=async()=>{for(let i=0;i<12;i++)if(await post(port,'Tick','news')!==200)return false;return true}
    try{
      for(let i=0;!await up();i++){assert(i<100,'never started');await delay(50)}
      const echo=official(port,'a'),orders=[],here=[]
      echo.private('orders.7').listen('.Ready',e=>orders.push(e.id))
      echo.join('room.7').here(x=>here.push(x.map(u=>u.id).sort()))
      const ghosts=await Promise.all(Array.from({length:20},()=>open(port)))
      ghosts.forEach((c,i)=>c.join('presence-room.7','g'+i))
      for(const c of ghosts)assert.equal(await answer(c),'pusher_internal:subscription_succeeded')
      await until(()=>here.length===1)
      const times=[]
      for(const [n,signal] of ['SIGSTOP','SIGKILL','restart'].entries()){
        const old=main(),traffic=load(port)
        await delay(300)
        const start=performance.now()
        if(signal==='restart')spawn('systemctl',['--user','restart',unit],{stdio:'inherit'});else process.kill(workers(old)[1],signal)
        await until(()=>main()!==old&&main()>0,15000)
        while(!await up())assert(performance.now()-start<15000,'still down after 15 s')
        times.push((performance.now()-start)/1000)
        await traffic.stop()
        assert(times[n]<10,`${signal}: back after ${times[n].toFixed(1)} s`)
        // The official client finds its way back, with nobody left from before.
        await until(()=>here.length===n+2,20000)
        assert.deepEqual(here.at(-1),['a'])
        assert.equal(await post(port,'Ready','private-orders.7',JSON.stringify({id:n})),200)
        await until(()=>orders.includes(n))
      }
      return `back after ${times[0].toFixed(1)} s from a frozen worker and ${times[1].toFixed(1)} s from a killed one, ${times[2].toFixed(1)} s for a restart on request, Echo reconnected, no ghosts in the room`
    }finally{execFileSync('systemctl',['--user','stop',unit])}
  },
}
const names=process.argv.length>2?process.argv.slice(2):Object.keys(tests)
let failed=0
try{
  for(const name of names){
    try{console.log('OK '+name+': '+await tests[name]())}
    catch(e){failed++;console.log('FAIL '+name+': '+e.message.replace(/\s+/g,' ').slice(0,220))}
    for(const c of clients.splice(0))c.ws.terminate()
    for(const c of children.splice(0))c.kill('SIGKILL')
  }
}finally{await close()}
process.exit(failed?1:0)
