"use strict";
// Owner login only. No P2P imports, binding, invitations or camera commands.
const fs=require("node:fs"), path=require("node:path"), readline=require("node:readline/promises");
const {Writable}=require("node:stream");
const DOMAINS=new Set(["https://security-app-eu.eufylife.com","https://security-app.eufylife.com"]);
function fail(label){throw new Error(label);}
const GUIDED=process.env.EUFY_GUIDE==="1",PAD="  ";
function say(text){console.log(GUIDED?String(text).split("\n").map(l=>l?PAD+l:l).join("\n"):text);}
function privateDir(dir){
  const st=fs.lstatSync(dir);
  if(!st.isDirectory()||st.isSymbolicLink()||st.uid!==process.getuid()||(st.mode&0o077))fail("private-directory-required");
}
function save(file,value){
  fs.writeFileSync(file,JSON.stringify(value,null,2)+"\n",{flag:"wx",mode:0o600});
}
async function ask(prompt,hidden=false){
  let mute=false;
  const out=new Writable({write(chunk,encoding,done){if(!mute)process.stdout.write(chunk,encoding);done();}});
  const rl=readline.createInterface({input:process.stdin,output:out,terminal:true});
  rl.on("SIGINT",()=>{process.stdout.write("\nCancelled.\n");process.exit(130);});
  try{const pending=rl.question((GUIDED?PAD:"")+prompt);mute=hidden;const value=await pending;if(hidden)process.stdout.write("\n");return value;}
  finally{mute=false;rl.close();}
}
function candidates(stations,model){
  if(!Array.isArray(stations))fail("invalid-camera-list");
  return stations.filter(s=>/^T84[01]0P[A-Z0-9]{8,20}$/.test(s?.station_sn||"")&&(!model||s.station_sn.startsWith(model)));
}
function validateStation(s){
  if(!candidates([s]).length)fail("unsupported-model");
  if(!["2.3.2.4","2.3.2.6"].includes(s.main_sw_version))fail("unsupported-firmware-version");
  if(![s.p2p_did,s.app_conn,s.member?.admin_user_id].every(v=>typeof v==="string"&&v.length>0&&v.length<4096))fail("incomplete-camera-metadata");
  if(!Number.isSafeInteger(s.device_type))fail("invalid-camera-type");
  return s;
}
function selectKey(response,serial,now=Date.now()){
  if(response?.status!==200||response?.data?.code!==0)fail("key-request-refused");
  const keys=response.data.data?.dsk_keys;
  if(!Array.isArray(keys))fail("invalid-key-response");
  const matches=keys.filter(k=>k.station_sn===serial);
  if(matches.length!==1)fail("key-target-mismatch");
  const k=matches[0];
  if(typeof k.dsk_key!=="string"||!k.dsk_key||k.dsk_key.length>1024||!Number.isSafeInteger(k.expiration)||k.expiration*1000<=now+120000)fail("expired-or-invalid-key");
  return k;
}
function loginStep(api,options){
  return new Promise((resolve,reject)=>{
    const clean=()=>{clearTimeout(timer);for(const [n,f] of handlers)api.removeListener(n,f);};
    const finish=v=>{clean();resolve(v);},bad=()=>{clean();reject(new Error("login-failed"));};
    const handlers=[["connect",()=>finish({kind:"ready"})],["tfa request",()=>finish({kind:"verification"})],
      ["captcha request",(id,item)=>finish({kind:"captcha",id,item})],["connection error",bad]];
    const timer=setTimeout(bad,60000);for(const [n,f] of handlers)api.on(n,f);
    Promise.resolve().then(()=>api.login(options)).catch(bad);
  });
}
async function main(){
  const args=process.argv.slice(2);let dir,model,visible=false,refresh=false,remember=false,account='default';
  while(args.length){const a=args.shift();if(a==="--state")dir=args.shift();else if(a==="--model")model=args.shift();else if(a==="--show-password")visible=true;else if(a==="--refresh")refresh=true;else if(a==='--remember')remember=true;else if(a==='--account')account=args.shift();else fail("invalid-arguments");}
  if(!dir||!process.stdin.isTTY||model&&!['T8400P','T8410P'].includes(model))fail("interactive-terminal-required");
  process.umask(0o077);privateDir(dir);
  const sessionFile=path.join(dir,"session.json");let previous;
  if(fs.existsSync(sessionFile)){
    if(!refresh)fail("session-already-exists");
    const fd=fs.openSync(sessionFile,fs.constants.O_RDONLY|fs.constants.O_NOFOLLOW);
    try{const st=fs.fstatSync(fd);if(!st.isFile()||st.uid!==process.getuid()||(st.mode&0o077)||st.size>32768)fail("invalid-previous-session");
      previous=JSON.parse(fs.readFileSync(fd,'utf8'));if(!/^T84[01]0P[A-Z0-9]{8,20}$/.test(previous.station_sn))fail("invalid-previous-session");}
    finally{fs.closeSync(fd);}
  }
  const {HTTPApi}=require('./client.js').loadCloudClient();
  const credentials=require('./credentials.js');credentials.accountName(account);
  let cached=null;
  try{cached=credentials.read(account);}catch{say('Saved sign-in is unavailable. You can sign in manually; no camera commands have been sent.');}
  remember=remember||cached!==null;
  if(!GUIDED||!remember)say(remember?'Your login session will be kept in macOS Keychain. Your password is not saved.':
    'Sign in to select a camera. Your password and cloud token are not saved. Use --remember to keep the login session in macOS Keychain.');
  let country=cached?.country,email=cached?.email;
  let api;
  try{
    let state;
    if(cached?.usable){
      try{
        api=await HTTPApi.initialize(country,email,'',cached.persistent);
        api.setToken(cached.token);api.setTokenExpiration(new Date(cached.expires_at));
        state=await loginStep(api,{force:false});
        say('Reused your saved sign-in.');
      }catch{api?.clearScheduleRenewAuthToken();api=undefined;say('Saved sign-in could not be reused. Please sign in again.');}
    }
    if(!state){
      country=country||(await ask("Account country code (e.g. NL): ")).trim().toUpperCase();
      email=email||(await ask("Eufy email: ")).trim();
      let password=await ask(`Eufy password (${visible?'visible':'hidden'}): `,!visible);
      if(!/^[A-Z]{2}$/.test(country)||!email||!password)fail("invalid-login-input");
      api=await HTTPApi.initialize(country,email,password);password='';
      state=await loginStep(api,{force:true});
    }
    for(let n=0;state.kind!=="ready"&&n<5;n++){
      if(state.kind==="verification")state=await loginStep(api,{verifyCode:(await ask("Verification code: ")).trim()});
      else{
        const m=/^data:image\/(png|jpeg);base64,([A-Za-z0-9+/=\r\n]+)$/.exec(state.item||"");
        if(!m||m[2].length>2000000)fail("unsupported-captcha");
        const image=path.join(dir,`captcha-${n}.${m[1]}`);fs.writeFileSync(image,Buffer.from(m[2],"base64"),{flag:"wx",mode:0o600});
        say(`Open this CAPTCHA image: ${image}`);
        state=await loginStep(api,{captcha:{captchaId:state.id,captchaCode:(await ask("CAPTCHA text: ")).trim()}});
        fs.unlinkSync(image);
      }
    }
    if(state.kind!=="ready")fail("verification-limit");
    const domain=api.getAPIBase().replace(/\/$/,"");if(!DOMAINS.has(domain))fail("unsupported-cloud-region");
    const stations=candidates(await api.getStationList(),model).filter(s=>!previous||s.station_sn===previous.station_sn);
    if(!stations.length)fail("no-supported-camera-in-account");
    stations.forEach((s,i)=>say(`${i+1}. ${s.station_sn.slice(0,6)} …${s.station_sn.slice(-4)} — firmware ${String(s.main_sw_version).replace(/[^0-9.]/g,'')}`));
    const choice=stations.length===1?'1':await ask("Camera number: ");if(!/^[1-9][0-9]*$/.test(choice))fail("invalid-selection");
    const station=validateStation(stations[Number(choice)-1]);
    if(api.getPersistentData()?.user_id!==station.member.admin_user_id)fail("camera-owner-login-required");
    const serial=station.station_sn;
    // Current membership, not stale cached owner IDs. Cloud must issue this target's key.
    const key=selectKey(await api.request({method:"post",endpoint:"v1/app/equipment/get_dsk_keys",
      data:{invalid_dsks:{[serial]:""},station_sns:[serial],transaction:String(Date.now())}}),serial);
    const destination=previous?path.join(dir,'refresh-'+require('node:crypto').randomUUID()+'.json'):sessionFile;
    save(destination,{schema:1,created_at:new Date().toISOString(),station_sn:serial,
      p2p_did:station.p2p_did,app_conn:station.app_conn,account_id:station.member.admin_user_id,
      dsk_key:key.dsk_key,dsk_expiration:key.expiration,device_type:station.device_type,
      firmware:station.main_sw_version,hardware:String(station.main_hw_version||""),cloud_domain:domain,
      wifi_mac:String(station.wifi_mac||""),bt_mac:String(station.bt_mac||""),cloud_ip:String(station.ip_addr||""),
      credential_account:remember?account:null});
    if(previous)fs.renameSync(destination,sessionFile);
    if(remember){
      try{
        credentials.store(account,{schema:1,country,email,token:api.getToken(),expires_at:api.getTokenExpiration()?.getTime(),persistent:api.getPersistentData()});
        if(!GUIDED)say('Login session saved in macOS Keychain.');
      }catch{say('Login succeeded, but Keychain retention failed. No plain-text token fallback was used.');}
    }
    if(!GUIDED)say(`Login complete. Private session: ${dir}\nNo camera commands sent.`);
  }finally{api?.clearScheduleRenewAuthToken();}
}
module.exports={candidates,validateStation,selectKey,loginStep};
if(require.main===module){
  const timer=setTimeout(()=>{console.error("Login timed out. No camera commands sent.");process.exit(1);},600000);
  main().then(()=>{clearTimeout(timer);process.exit(0);},e=>{clearTimeout(timer);
    const safe=new Set(["private-directory-required","unsupported-model","unsupported-firmware-version","incomplete-camera-metadata","invalid-camera-type","key-request-refused","invalid-key-response","key-target-mismatch","expired-or-invalid-key","login-failed","invalid-arguments","interactive-terminal-required","session-already-exists","invalid-login-input","unsupported-captcha","verification-limit","unsupported-cloud-region","no-supported-camera-in-account","invalid-selection","invalid-camera-list","camera-owner-login-required","invalid-previous-session"]);
    safe.add('client-dependency-unavailable');safe.add('unreviewed-client-version');
    safe.add('invalid-account-name');
    console.error(`Login stopped: ${safe.has(e.message)?e.message:'local-or-cloud-error'}. No camera commands sent.`);process.exit(1);
  });
}
