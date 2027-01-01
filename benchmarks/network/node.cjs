// uWebSockets.js and Socket.IO for the comparison, one process per CPU on one port.
// Processes pass events to each other over local UDP.
const {readFileSync}=require('node:fs')
const {WORKER,WORKERS}=process.env,base=18771
const bus=require('node:dgram').createSocket('udp4')
bus.bind(base+Number(WORKER),'127.0.0.1')
const publish=text=>{for(let i=0;i<WORKERS;i++)bus.send(text,base+i,'127.0.0.1')}
if(process.argv[2]==='uwebsockets'){
  const app=require('uWebSockets.js').SSLApp({key_file_name:'key.pem',cert_file_name:'cert.pem'})
  bus.on('message',text=>app.publish('bench',text,false,false))
  app.ws('/*',{compression:0,idleTimeout:0,message(ws,data){
    const text=Buffer.from(data).toString()
    if(text==='SUB'){ws.subscribe('bench');ws.send('OK')}
    else if(text.startsWith('PUB '))publish(text.slice(4))
  }}).listen('0.0.0.0',8443,ok=>{if(!ok)process.exit(1)})
}else{
  const https=require('node:https').createServer({key:readFileSync('key.pem'),cert:readFileSync('cert.pem')})
  const io=new (require('socket.io').Server)(https,{transports:['websocket'],perMessageDeflate:false})
  bus.on('message',text=>io.to('bench').emit('tick',JSON.parse(text)))
  io.on('connection',s=>{
    s.on('sub',()=>{s.join('bench');s.emit('ok')})
    s.on('pub',data=>publish(JSON.stringify(data)))
  })
  https.listen({port:8443,host:'0.0.0.0',reusePort:true})
}
