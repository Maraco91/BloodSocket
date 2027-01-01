// The container image: no privileges, read-only, kTLS in both directions, a clean
// stop, and a restart by Docker when a worker dies.
import {execFileSync} from 'node:child_process'
import {createHash,createHmac,randomBytes} from 'node:crypto'
import {strict as assert} from 'node:assert'
import {setTimeout as delay} from 'node:timers/promises'
import {dirname} from 'node:path'
import {readFileSync} from 'node:fs'
import {request} from 'node:https'
import WebSocket from 'ws'

const docker=(...args)=>execFileSync('docker',args,{encoding:'utf8',stdio:['ignore','pipe','inherit']}).trim()
const image='bloodsocket:test',secret=randomBytes(32).toString('hex'),certs=dirname(process.env.BS_TLS_CERT)
const mac=text=>createHmac('sha256',secret).update(text).digest('hex')
const {version}=JSON.parse(readFileSync('package.json','utf8'))
assert.equal(readFileSync('compose.yaml','utf8').match(/image: (.*)/)[1],'ghcr.io/maraco91/bloodsocket:'+version)
docker('build','-q','-t',image,'.')
const id=docker('run','-d','--restart','on-failure','--read-only','--cap-drop','ALL','--security-opt','no-new-privileges',
  '--user',process.getuid()+':'+process.getgid(),'-v',certs+':/certs:ro','-p','127.0.0.1::8443',
  '-e','BS_TLS_CERT=/certs/cert.pem','-e','BS_TLS_KEY=/certs/key.pem','-e','BS_APP_ID=app','-e','BS_APP_KEY=key',
  '-e','BS_APP_SECRET='+secret,'-e','BS_ORIGINS=https://demo.test',image)
const state=f=>docker('inspect','-f',f,id)
async function healthy(){
  for(let i=0;state('{{.State.Health.Status}}')!=='healthy';i++){
    if(i>150)throw Error('not healthy: '+docker('logs','--tail','20',id))
    await delay(100)
  }
  return Number(docker('port',id,'8443').split(':').pop())
}
const received=n=>Number(docker('exec',id,'cat','/proc/net/tls_stat').match(/TlsRxSw\s+(\d+)/)?.[1]??0)+n
async function deliver(port,count){
  const clients=await Promise.all(Array.from({length:count},()=>new Promise((ok,no)=>{
    const ws=new WebSocket(`wss://127.0.0.1:${port}/app/key`,{origin:'https://demo.test'})
    ws.got=new Promise(done=>ws.on('message',b=>{
      const m=JSON.parse(b)
      if(m.event==='pusher:connection_established')
        ws.send(JSON.stringify({event:'pusher:subscribe',data:{channel:'private-a',auth:'key:'+mac(JSON.parse(m.data).socket_id+':private-a')}}))
      else if(m.event==='pusher_internal:subscription_succeeded')ok(ws)
      else done(m)
    }))
    ws.on('error',no)
  })))
  const body=JSON.stringify({name:'Ready',channel:'private-a',data:'{"n":1}'}),path='/apps/app/events'
  const query=`auth_key=key&auth_timestamp=${Math.floor(Date.now()/1000)}&auth_version=1.0&body_md5=${createHash('md5').update(body).digest('hex')}`
  const status=await new Promise((ok,no)=>request(`https://127.0.0.1:${port}${path}?${query}&auth_signature=${mac(`POST\n${path}\n${query}`)}`,
    {method:'POST',headers:{'Content-Length':Buffer.byteLength(body)}},r=>{r.resume();ok(r.statusCode)}).on('error',no).end(body))
  assert.equal(status,200)
  for(const ws of clients){const m=await ws.got;assert.equal(m.event,'Ready');assert.equal(m.data,'{"n":1}')}
  return clients
}
try{
  let port=await healthy()
  const before=received(0),clients=await deliver(port,100),compact=received(0)-before
  assert(compact>=100,`only ${compact} sockets of 100 receive through kTLS`)
  assert(docker('logs',id).includes('BloodSocket '+version))
  assert.equal(docker('exec',id,'cat','/proc/1/comm'),'launcher')
  assert.match(docker('exec',id,'cat','/proc/1/status'),/CapEff:\s+0+\n/)
  clients.forEach(c=>c.terminate())
  console.log(`OK image read-only and without capabilities, 100 clients served through kTLS`)
  // PID 1 inherits orphans, such as those of a health check that timed out.
  docker('exec',id,'sh','-c','(sleep 0.2 &) ; (sleep 60 &)')
  await delay(1500)
  assert.equal(state('{{.State.Running}} {{.RestartCount}}'),'true 0','an orphan process stopped the server')
  console.log('OK orphan processes do not stop the group')
  const worker=docker('exec',id,'cat','/proc/1/task/1/children').split(' ')[0],killed=Date.now()
  docker('exec',id,'bash','-c','kill -9 '+worker)
  while(state('{{.RestartCount}}')==='0'){assert(Date.now()-killed<15000,'no restart');await delay(50)}
  port=await healthy()
  ;(await deliver(port,10)).forEach(c=>c.terminate())
  console.log(`OK killed worker, Docker restarted the container and it delivers again after ${((Date.now()-killed)/1000).toFixed(1)} s`)
  const asked=Date.now()
  docker('stop',id)
  assert.equal(state('{{.State.ExitCode}}'),'0')
  assert(Date.now()-asked<8000)
  console.log(`OK docker stop, exit code 0 in ${((Date.now()-asked)/1000).toFixed(1)} s`)
}finally{docker('rm','-f',id)}
