"use strict";
// One selected local camera; only normal reboot or request-update commands.
const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto');
const {clientPath}=require('./client.js');
const {isPrivate,openPlain}=require('./private_files.js');
const EXPECTED='fdac9bcd6a52e5ba72b3a078c6130793a2a6459c7e87a77093da4b05c7d5bdae';
function read(file){const fd=openPlain(file);try{
 const s=fs.fstatSync(fd);if(!s.isFile()||!isPrivate(s)||s.size>32768)throw Error('invalid-session');
 return JSON.parse(fs.readFileSync(fd,'utf8'));}finally{fs.closeSync(fd);}}
function guard(client,command){let dispatched=false;const send=client._sendCommand.bind(client),resend=client.resendNotAcknowledgedCommand.bind(client);
 const type=m=>m?.p2pCommand?.commandType??m?.commandType;
 client._sendCommand=async m=>{if(type(m)===command){if(dispatched||!m.p2pCommand)return;dispatched=true;}return send(m);};
 client.resendNotAcknowledgedCommand=n=>{if(type(client.messageStates.get(n))===command)return;return resend(n);};
}
async function main(){
 const [file,ip,action]=process.argv.slice(2);
 if(process.argv.length!==5||!['connect','reboot','update'].includes(action))throw Error('invalid-arguments');
 const session=read(file),s=session;
 if(!/^T84[01]0P[A-Z0-9]{8,20}$/.test(s.station_sn)||!(s.firmware==='2.3.2.4'||s.firmware==='2.3.2.6')||s.dsk_expiration*1000<Date.now()+120000)throw Error('invalid-or-expired-session');
 if(!/^(10\.|192\.168\.|172\.(1[6-9]|2[0-9]|3[01])\.)/.test(ip)||!require('node:net').isIPv4(ip))throw Error('invalid-address');
 const source=clientPath('p2p/session.js');
 if(crypto.createHash('sha256').update(fs.readFileSync(source)).digest('hex')!==EXPECTED)throw Error('unreviewed-client');
 const logging=require(clientPath('logging.js'));logging.setLoggingLevel('all',logging.LogLevel.Off);
 const {P2PClientProtocol}=require(source),{P2PConnectionType,CommandType}=require(clientPath('p2p/types.js'));
 if(CommandType.CMD_HUB_REBOOT!==1034||CommandType.CMD_SET_UPGRADE!==1238)throw Error('command-map-changed');
 const raw={station_sn:s.station_sn,p2p_did:s.p2p_did,app_conn:s.app_conn,station_name:'selected camera',device_type:s.device_type,
  member:{admin_user_id:s.account_id},devices:[{device_sn:s.station_sn,device_channel:0,device_type:s.device_type}],main_sw_version:s.firmware,main_hw_version:s.hardware};
 const api={isConnected:()=>true,updateUserPassword:()=>{},request:async r=>{
  if(r.endpoint!=='v1/app/equipment/get_dsk_keys'||s.dsk_expiration*1000<Date.now()+120000)throw Error('unexpected-key-request');
  return {status:200,data:{code:0,data:{dsk_keys:[{station_sn:s.station_sn,dsk_key:s.dsk_key,expiration:s.dsk_expiration}]}}};}};
 const client=new P2PClientProtocol(raw,api,undefined,undefined,undefined,true);
 const command=action==='reboot'?1034:1238;guard(client,command);client.setConnectionType(P2PConnectionType.ONLY_LOCAL);
 let sent=false,done=false,connected=false;
 const emit=x=>process.stdout.write(JSON.stringify(x)+'\n');
 const finish=async(code,event)=>{if(done)return;done=true;emit({event,sent});try{await client.close();}catch{}setTimeout(()=>process.exit(code),150);};
 process.on('SIGINT',()=>finish(130,'interrupted'));process.on('SIGTERM',()=>finish(143,'terminated'));
 function send(){
  if(!connected||sent||done)return;
  if(s.dsk_expiration*1000<Date.now()+120000){finish(2,'key-expired');return;}
  sent=true;emit({event:'command_dispatched',command});
  client.sendCommandWithInt(command===1034?{commandType:1034,value:0,strValue:s.account_id,channel:255}:{commandType:1238,value:0,channel:0});
  setTimeout(()=>finish(5,'result_unconfirmed'),15000);
 }
 const input=require('node:readline').createInterface({input:process.stdin}).on('line',line=>{if(line==='send')send();});
 // Windows has no signal to end this with: there, a closed input is the request.
 if(process.platform==='win32'&&action==='update')input.on('close',()=>finish(143,'terminated'));
 client.once('connect',address=>{
  if(address.host!==ip){finish(2,'unexpected-peer');return;}
  connected=true;emit({event:'connected',target_matches:true});
  if(action==='connect'){finish(0,'connection_verified');return;}
 });
 client.on('command',r=>{if(r.command_type===command&&sent){emit({event:'command_result',return_code:r.return_code});finish(r.return_code===0?0:1,'result_received');}});
 client.on('close',()=>{if(!done)finish(sent?5:1,'connection_closed');});
 setTimeout(()=>{if(!connected)finish(1,'connection_timeout');},45000);
 setTimeout(()=>finish(1,'session_timeout'),180000);
 await client.connect(ip);
}
module.exports={guard};
if(require.main===module)main().catch(()=>{console.error(JSON.stringify({event:'local_or_connection_error'}));process.exit(1);});
