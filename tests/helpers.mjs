// Starts servers for the tests, with a secret and a port of their own, and stops them.
import {randomBytes} from 'node:crypto'
import {createServer} from 'node:net'
import {once} from 'node:events'
import {spawn} from 'node:child_process'
import {setTimeout as delay} from 'node:timers/promises'

const used=new Set()
export async function port(){
  const s=createServer()
  s.listen(0,'127.0.0.1')
  await once(s,'listening')
  const n=s.address().port
  await new Promise(r=>s.close(r))
  if(used.has(n))return port()
  used.add(n)
  return n
}
export async function until(fn,ms=12000){
  const limit=Date.now()+ms
  while(!fn()){
    if(Date.now()>limit)throw Error('timeout '+String(fn).slice(0,100))
    await delay(15)
  }
}
export async function lab(){
  const children=new Set()
  async function stopOne(p){
    if(!p||p.exitCode!==null||p.signalCode)return
    p.kill('SIGTERM')
    await until(()=>p.exitCode!==null||p.signalCode,5500)
  }
  async function close(){
    await Promise.all([...children].map(stopOne))
  }
  async function start(cmd,args,env,match){
    const p=spawn(cmd,args,{env,stdio:['ignore','pipe','pipe']})
    children.add(p)
    let output=''
    p.log=''
    p.stderr.on('data',v=>{p.log+=v;process.stderr.write(v)})
    p.on('error',e=>{output=e.message})
    p.on('exit',()=>children.delete(p))
    p.stdout.on('data',v=>{output+=v})
    await until(()=>output.includes(match)||!children.has(p),120000)
    if(!output.includes(match))throw Error('Failed to launch '+cmd+' '+output.slice(-300))
    return p
  }
  try{
    const cfg={app:'testapp',key:'testkey',secret:randomBytes(32).toString('hex')}
    async function node(workers=4,extra={}){
      const tls=await port()
      const env={...process.env,BS_APP_ID:cfg.app,BS_APP_KEY:cfg.key,BS_APP_SECRET:cfg.secret,
        BS_HOST:'127.0.0.1',BS_PUBLIC:'news',BS_ORIGINS:'https://demo.test',BS_PORT:String(tls)}
      Object.assign(env,extra,{BS_WORKERS:String(workers)})
      const p=await start('bash',['bin/start.sh'],env,'STARTED')
      for(let i=0;;i++){
        try{if((await fetch('https://127.0.0.1:'+tls+'/healthz')).ok)break}catch{}
        if(i>100||p.exitCode!==null)throw Error('health check failed')
        await delay(50)
      }
      return {tls,pid:p.pid,process:p,log:()=>p.log,stop:()=>stopOne(p)}
    }
    return {cfg,node,close}
  }catch(e){await close();throw e}
}
