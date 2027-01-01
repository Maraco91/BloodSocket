import WebSocket from 'ws'
import {once} from 'node:events'
import {connect} from 'node:tls'
import {createHash,createHmac} from 'node:crypto'
import {strict as assert} from 'node:assert'
import {lab,until} from './helpers.mjs'
const {cfg,node,close}=await lab()
const clients=[]
try{
 const {tls,log}=await node(4)
 const addr='127.0.0.1:'+tls
 const at=port=>'wss://127.0.0.1:'+port+'/app/'+cfg.key+'?protocol=7',endpoint=at(tls)
 const mac=s=>createHmac('sha256',cfg.secret).update(s).digest('hex')
 await assert.rejects(once(new WebSocket(endpoint.replace(cfg.key,'wrong'),{origin:'https://demo.test'}),'open'))
 const [,refused]=await once(new WebSocket(endpoint,{origin:'https://other.invalid'}),'unexpected-response')
 refused.resume()
 assert.equal(refused.statusCode,403)
 await until(()=>log().includes('page refused: https://other.invalid is not in BS_ORIGINS\n'))
 // One line a minute, whoever asks, and no way to write a line of one's own.
 const single=await node(1)
 for(const origin of ['https://a.invalid\nforged\u001b[2J','https://b.invalid','x'.repeat(4000)]){
   const socket=connect({host:'127.0.0.1',port:single.tls})
   socket.write(`GET /app/${cfg.key} HTTP/1.1\r\nHost: x\r\nOrigin: ${origin}\r\n\r\n`)
   assert.match(String((await once(socket,'data'))[0]),/^HTTP\/1\.1 403 /)
   socket.destroy()
 }
 await single.stop()
 assert.equal(single.log(),'page refused: https://a.invalid?forged?[2J is not in BS_ORIGINS\n')
 const open=async(port=tls)=>{
   const ws=new WebSocket(at(port),{origin:'https://demo.test'})
   clients.push(ws)
   const queue=[]
   ws.on('message',buf=>queue.push(JSON.parse(buf)))
   const next=async()=>{await until(()=>queue.length>0);return queue.shift()}
   const send=(event,data)=>ws.send(JSON.stringify({event,data}))
   const hello=await next()
   assert.equal(hello.event,'pusher:connection_established')
   assert(ws._socket.authorized)
   return {ws,send,next,id:JSON.parse(hello.data).socket_id}
 }
 const a=await open(),b=await open()
 a.send('pusher:ping',{})
 assert.equal((await a.next()).event,'pusher:pong')
 for(const channel of ['other','private-encrypted-demo','private-orders.7','presence-demo']){
   b.send('pusher:subscribe',{channel,auth:cfg.key+':'+mac(a.id+':'+channel)})
   assert.equal((await b.next()).event,'pusher:error')
 }
 // An encrypted channel needs the same signature as a private one, and has no whispers.
 b.send('pusher:subscribe',{channel:'private-encrypted-demo',auth:cfg.key+':'+mac(b.id+':private-encrypted-demo')})
 assert.equal((await b.next()).event,'pusher_internal:subscription_succeeded')
 b.ws.send(JSON.stringify({event:'client-typing',channel:'private-encrypted-demo',data:{}}))
 assert.equal((await b.next()).event,'pusher:error')
 // BS_PUBLIC takes names and beginnings of names, and never opens a private channel.
 const wide=await node(1,{BS_PUBLIC:'news,chat.*,private-*,presence-*'}),guest=await open(wide.tls)
 for(const [channel,event] of [['news','pusher_internal:subscription_succeeded'],['chat.42','pusher_internal:subscription_succeeded'],
   ['newsletter','pusher:error'],['chat','pusher:error'],['private-orders.7','pusher:error'],['presence-room.7','pusher:error']]){
   guest.send('pusher:subscribe',{channel})
   assert.equal((await guest.next()).event,event,channel)
 }
 await wide.stop()
 console.log('OK WSS, certificate, app key, origin, private signatures bound to socket, public names and wildcards, ping')
 const path='/apps/'+cfg.app+'/events'
 async function post(data,change='',offset=0){
   const body=JSON.stringify({name:'Tick',channel:'news',data:JSON.stringify(data)})
   const hash=createHash('md5').update(body).digest('hex')
   const query='auth_key='+cfg.key+'&auth_timestamp='+(Math.floor(Date.now()/1000)+offset)+'&auth_version=1.0&body_md5='+hash
   const signature=mac('POST\n'+path+'\n'+query)
   const res=await fetch('https://'+addr+path+'?'+query+'&auth_signature='+signature,{method:'POST',body:body+change})
   await res.text()
   return res.status
 }
 const members=await Promise.all(Array.from({length:64},open))
 for(const m of members)m.send('pusher:subscribe',{channel:'news'})
 for(const m of members)assert.equal((await m.next()).event,'pusher_internal:subscription_succeeded')
 assert.equal(await post({},' '),401)
 assert.equal(await post({},'',-600),401)
 assert.equal(await post({value:'x'.repeat(10240)}),413)
 const messages=Array.from({length:12},(_,i)=>({i,value:'à'.repeat(3100)}))
 for(const m of messages)assert.equal(await post(m),200)
 for(const m of members)for(const d of messages){
    const e=await m.next()
    assert.equal(e.event,'Tick')
    assert.deepEqual(JSON.parse(e.data),d)
 }
 console.log('OK signed HTTPS, modified body, stale timestamp, size limit, 768 ordered UTF-8 deliveries')
}finally{
 for(const c of clients)c.terminate()
 await close()
}
