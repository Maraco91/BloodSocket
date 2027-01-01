// Checks every run in ../results/network and writes ../results/network.csv, one line for
// each server and number of clients. Prints the same as a table. Every number is the
// average of the runs: the two targets are not equally fast, and each one counts the same.
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const folder=path.join(__dirname,'../results/network')
const names={bloodsocket:'BloodSocket, io_uring','bloodsocket-send':'BloodSocket, as in Docker','bloodsocket-no-ktls':'BloodSocket, without kernel TLS',
  uwebsockets:'µWebSockets.js',sockudo:'Sockudo',socketio:'Socket.IO',reverb:'Laravel Reverb'}
const versions={'bloodsocket-send':'bloodsocket','bloodsocket-no-ktls':'bloodsocket'}
const mean=a=>a.reduce((s,x)=>s+x,0)/a.length
const at=(sorted,p)=>sorted[Math.ceil(sorted.length*p/100)-1]
const median=a=>{const s=[...a].sort((x,y)=>x-y),m=s.length>>1;return s.length%2?s[m]:(s[m-1]+s[m])/2}

const groups=new Map
for(const file of fs.readdirSync(folder).filter(f=>f.endsWith('.csv')).sort()){
  const run=file.slice(0,-4),info=JSON.parse(fs.readFileSync(path.join(folder,run+'.json'),'utf8'))
  const [header,...lines]=fs.readFileSync(path.join(folder,file),'utf8').trim().split('\n'),columns=header.split(',')
  assert.equal(lines.length,info.events+1,run)
  const rows=lines.map((line,i)=>{
    const r=Object.fromEntries(line.split(',').map((v,j)=>[columns[j],j?+v:v]))
    assert(r.server===info.server&&r.event===i&&r.clients===info.clients&&r.received===info.clients,run+' event '+i)
    assert(r.p50_ms>0&&r.p50_ms<=r.p95_ms&&r.p95_ms<=r.p99_ms&&r.p99_ms<=r.last_ms,run+' event '+i)
    return r
  }).slice(1) // the first event is a warm-up
  const key=info.clients+' '+info.server
  if(!groups.has(key))groups.set(key,[])
  groups.get(key).push({run,info,rows})
}
const table=[...groups.values()].map(runs=>{
  const {server,clients}=runs[0].info,all=runs.flatMap(r=>r.rows)
  const sorted=runs.map(r=>r.rows.map(x=>x.last_ms).sort((a,b)=>a-b)),medians=sorted.map(median)
  // The group is what a container is charged for. The machine also counts what the kernel
  // does not charge to anyone, which for kernel TLS is a lot.
  const machine=mean(runs.map(r=>r.info.memory_after_events.machine_MiB)),group=mean(runs.map(r=>r.info.memory_after_events.used_MiB))
  return {server:names[server],version:runs[0].info.target.versions[versions[server]??server],clients,runs:runs.length,events:all.length,
    median_ms:mean(medians),p99_ms:mean(sorted.map(l=>at(l,99))),max_ms:Math.max(...sorted.map(l=>l.at(-1))),lowest_run_ms:Math.min(...medians),highest_run_ms:Math.max(...medians),
    half_the_clients_ms:mean(all.map(r=>r.p50_ms)),cpu_ms:mean(all.map(r=>r.server_cpu_ms)),generator_cpu_ms:mean(all.map(r=>r.generator_cpu_ms)),
    steal_percent:100*mean(all.map(r=>r.steal_ms))/mean(all.map(r=>r.machine_cpu_ms)),
    machine_memory_MiB:machine,group_memory_MiB:group,machine_KiB_per_client:machine*1024/clients,
    seconds_to_connect:mean(runs.map(r=>r.info.seconds_to_connect))}
}).sort((a,b)=>b.clients-a.clients||a.median_ms-b.median_ms)
const text=v=>typeof v==='number'&&!Number.isInteger(v)?String(+v.toFixed(2)):String(v)
const quoted=v=>/,/.test(v)?`"${v}"`:v
fs.writeFileSync(path.join(folder,'../network.csv'),[Object.keys(table[0]).join(','),...table.map(r=>Object.values(r).map(text).map(quoted).join(','))].join('\n')+'\n')
const n=(v,d=0)=>v.toLocaleString('en-US',{minimumFractionDigits:d,maximumFractionDigits:d})
for(const clients of new Set(table.map(r=>r.clients))){
  console.log(`\n${n(clients)} clients\n\n| Server | Median | p99 | CPU per event | Memory of the machine | Per connection |\n|---|---:|---:|---:|---:|---:|`)
  for(const r of table.filter(r=>r.clients===clients))console.log(`| ${r.server} ${r.version} | ${n(r.median_ms)} ms | ${n(r.p99_ms)} ms | ${n(r.cpu_ms/1000,2)} s | ${n(r.machine_memory_MiB)} MiB | ${n(r.machine_KiB_per_client,1)} KiB |`)
}
