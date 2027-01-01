// Serves the landing page and its docs, and signs visitors into its presence room. No dependencies.
// The app secret stays here: the page only gets a signature for one socket and one room.
//   BS_APP_KEY, BS_APP_SECRET  same values as the BloodSocket server
//   PORT                       default 4000, on 127.0.0.1 only
//   LIVE_URL                   public address of BloodSocket, for example wss://ws.example.org:8443
// Without LIVE_URL the page connects here and the bytes go through to BloodSocket on this
// computer, so a browser needs no certificate for a local try. BS_TLS_CERT is then required.
import {createServer} from 'node:http'
import {createHmac,randomBytes} from 'node:crypto'
import {readFileSync} from 'node:fs'
import {connect} from 'node:tls'
const {BS_APP_KEY:key,BS_APP_SECRET:secret,BS_TLS_CERT:cert,BS_PORT='8443',PORT='4000',LIVE_URL:url}=process.env
if(!key||!secret||!(url||cert))throw Error('Set BS_APP_KEY, BS_APP_SECRET and LIVE_URL or BS_TLS_CERT')
const pages={'/':'index.html','/index.html':'index.html','/docs.html':'docs.html'},ca=url?null:readFileSync(cert)
const send=(res,code,type,body)=>res.writeHead(code,{'Content-Type':type,'Cache-Control':'no-store','X-Content-Type-Options':'nosniff'}).end(body)
const json=(res,code,value)=>send(res,code,'application/json',JSON.stringify(value))

function sign(text){
  let q;try{q=JSON.parse(text)}catch{return null}
  const {socket_id:socket,channel}=q??{}
  if(typeof socket!=='string'||!/^\d{1,20}\.\d{1,20}$/.test(socket)||typeof channel!=='string'||!/^presence-landing-1?\d$/.test(channel))return null
  // A fresh random id for every connection. Nothing about the visitor is stored or sent.
  const channel_data=JSON.stringify({user_id:randomBytes(6).toString('hex'),user_info:{}})
  return {auth:key+':'+createHmac('sha256',secret).update(`${socket}:${channel}:${channel_data}`).digest('hex'),channel_data}
}
const server=createServer({requestTimeout:10000},(req,res)=>{
  const path=req.url.split('?')[0]
  if(req.method==='GET'&&Object.hasOwn(pages,path))return send(res,200,'text/html; charset=utf-8',readFileSync(new URL(pages[path],import.meta.url)))
  if(req.method==='GET'&&path==='/live.json')return json(res,200,{key,url:url??null})
  if(req.method!=='POST'||path!=='/live/auth')return json(res,404,{error:'not found'})
  let body=''
  req.setEncoding('utf8').on('data',part=>{body+=part;if(body.length>512)req.destroy()})
     .on('end',()=>{const signed=sign(body);json(res,signed?200:403,signed??{error:'refused'})}).on('error',()=>{})
})
server.on('upgrade',(req,socket,head)=>{
  socket.on('error',()=>{})
  if(url||!req.url.startsWith('/app/'))return socket.destroy()
  const up=connect({host:'127.0.0.1',port:+BS_PORT,ca,servername:'localhost'},()=>{
    let text=`GET ${req.url} HTTP/1.1\r\n`
    for(let i=0;i<req.rawHeaders.length;i+=2)text+=`${req.rawHeaders[i]}: ${req.rawHeaders[i+1]}\r\n`
    up.write(text+'\r\n');up.write(head);up.pipe(socket).pipe(up)
  })
  up.on('error',()=>socket.destroy()).on('close',()=>socket.destroy());socket.on('close',()=>up.destroy())
})
server.listen(+PORT,'127.0.0.1',()=>console.log(`Landing page on http://localhost:${PORT}`))
