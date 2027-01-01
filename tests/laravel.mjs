import {setDefaultResultOrder} from 'node:dns'
import {spawn} from 'node:child_process'
import {randomBytes} from 'node:crypto'
import {strict as assert} from 'node:assert'
import {setTimeout as delay} from 'node:timers/promises'
import {once} from 'node:events'
import WebSocket from 'ws'
import {createEcho} from '../laravel/stubs/resources/js/bloodsocket/client.mjs'
import {lab,until,port} from './helpers.mjs'

setDefaultResultOrder('ipv4first')
const {cfg,node,close}=await lab()
const clients=[],token=randomBytes(32).toString('hex')
let php,probe
try{
  const a=await node(4),b=a
  const addr='127.0.0.1:'+await port(),base='http://'+addr
  php=spawn('php',['-S',addr,'tests/laravel-app.php'],{stdio:['ignore','ignore','inherit'],env:{
    ...process.env,LAB_TOKEN:token,APP_ENV:'testing',APP_DEBUG:'false',APP_KEY:'base64:'+randomBytes(32).toString('base64'),
    LOG_CHANNEL:'stderr',SESSION_DRIVER:'array',CACHE_STORE:'array',BROADCAST_CONNECTION:'bloodsocket',
    QUEUE_CONNECTION:'sync',BLOOD_APP_ID:cfg.app,BLOOD_APP_KEY:cfg.key,BLOOD_APP_SECRET:cfg.secret,
    BLOOD_HOST:'127.0.0.1',BLOOD_PORT:String(b.tls),BLOOD_ENCRYPTION_KEY:randomBytes(32).toString('base64')
  }})
  await once(php,'spawn')
  for(let i=0;;i++){
    try{if((await fetch(base+'/ready')).ok)break}catch{}
    if(i>100||php.exitCode!=null)throw Error('PHP startup')
    await delay(50)
  }
  async function post(uid,path,body={},headers={}){
    return fetch(base+path,{method:'POST',headers:{Accept:'application/json',Authorization:'Bearer '+token,
      'X-Test-User':String(uid),...headers},body:new URLSearchParams(body)})
  }
  const authorize=(uid,id,ch)=>post(uid,'/broadcasting/auth',{socket_id:id,channel_name:ch})
  assert.equal((await authorize(8,'123.234','private-orders.7')).status,403)
  assert.equal((await authorize(7,'123.234','presence-room.9')).status,403)
  assert.equal((await authorize(8,'123.234','private-encrypted-orders.7')).status,403)
  console.log('OK Laravel policies reject a foreign order and a forbidden room')
  function open(uid,host){
    const c=createEcho({key:cfg.key,host:'localhost',port:host.tls,withoutInterceptors:true,authorization:{
      async customHandler({socketId,channelName},done){
        try{
          const r=await authorize(uid,socketId,channelName)
          if(!r.ok)throw Error('Auth '+r.status)
          done(null,await r.json())
        }catch(e){console.error(e);done(e,null)}
      }
    }})
    clients.push(c)
    return c
  }
  const alice=open(7,a),bruno=open(8,b)
  const here=[],joins=[],leaves=[],whisper=[],self=[],orders=[],ready=[],news=[],room=[],privateBatch=[]
  const channel=alice.join('room.7').here(x=>here.push(x)).joining(x=>joins.push(x)).leaving(x=>leaves.push(x))
    .listenForWhisper('typing',x=>whisper.push(x)).listen('.Alert',e=>room.push(e.seq))
  await until(()=>here.length===1,30000)
  assert.deepEqual(here[0],[{id:'7',name:'Alice'}])
  const other=bruno.join('room.7').here(x=>here.push(x)).listenForWhisper('typing',x=>self.push(x))
  await until(()=>here.length===2&&joins.length===1)
  assert.deepEqual(here[1].map(x=>x.id).sort(),['7','8'])
  assert.equal(joins[0].name,'Bruno')
  other.whisper('typing',{text:'hello'})
  await until(()=>whisper.length===1)
  assert.equal(whisper[0].text,'hello')
  const tab=open(7,b)
  tab.join('room.7').here(x=>here.push(x))
  await until(()=>here.length===3)
  assert.equal(here[2].length,2)
  assert.equal(joins.length,1)
  console.log('OK four native workers on one endpoint, presence snapshot, joining, multiple tabs, client whisper')
  alice.private('orders.7').subscribed(()=>ready.push(1)).listen('.OrderReady',e=>orders.push(['sender',e.order]))
    .listen('.Alert',e=>privateBatch.push(e.seq))
  tab.private('orders.7').subscribed(()=>ready.push(2)).listen('.OrderReady',e=>orders.push(['tab',e.order]))
  alice.channel('news').subscribed(()=>ready.push(3)).listen('.Alert',e=>news.push(e.seq))
  const secrets=[],wire=[]
  alice.encryptedPrivate('orders.7').subscribed(()=>ready.push(4)).listen('.Secret',e=>secrets.push(e.pin))
  alice.connector.pusher.connection.bind('message',m=>{if(m.event==='Secret')wire.push(m)})
  await until(()=>ready.length===4)
  const result=await post(7,'/emit',{}, {'X-Socket-ID':alice.socketId()})
  assert.equal(result.status,200)
  console.log('PHP versions',await result.json())
  await until(()=>news.length>=2&&room.length>=1&&privateBatch.length>=1&&orders.length>=1)
  bruno.leave('room.7')
  await until(()=>leaves.length===1)
  assert.equal(leaves[0].name,'Bruno')
  assert.deepEqual(orders,[['tab',271]])
  assert.deepEqual(news,[1,2])
  assert.deepEqual(room,[1])
  assert.deepEqual(privateBatch,[3])
  assert.deepEqual(self,[])
  await until(()=>secrets.length===1)
  assert.deepEqual(secrets,['swordfish'])
  assert.deepEqual(Object.keys(wire[0].data).sort(),['ciphertext','nonce'])
  assert(wire.length===1&&!JSON.stringify(wire).includes('swordfish'),'the secret was sent in clear')
  console.log('OK encrypted channel: Laravel encrypts, the server sees no data, Echo decrypts')
  console.log('OK ShouldBroadcastNow, toOthers, HTTPS multi-channel + triggerBatch, leaving, no self-echo')
  probe=new WebSocket('wss://127.0.0.1:'+a.tls+'/app/'+cfg.key)
  const id=JSON.parse(JSON.parse((await once(probe,'message'))[0]).data).socket_id
  async function deny(msg){
    const reply=once(probe,'message')
    probe.send(JSON.stringify(msg))
    assert.equal(JSON.parse((await reply)[0]).event,'pusher:error')
  }
  const signed=await (await authorize(7,id,'presence-room.7')).json()
  signed.channel_data=signed.channel_data.replace('Alice','Eve')
  await deny({event:'pusher:subscribe',data:{channel:'presence-room.7',...signed}})
  await deny({event:'client-typing',channel:'presence-room.7',data:{text:'invalid'}})
  await deny({event:'client-typing',channel:'news',data:{}})
  assert.equal(whisper.length,1)
  console.log('OK altered signed member, unauthorized and public whispers rejected')
}finally{
  probe?.terminate()
  for(const c of clients)c.disconnect()
  php?.kill()
  await close()
}
