"use strict";
// Opt-in token retention. The password is never retained; secrets reach the
// native Keychain helper over stdin and are never returned by the CLI commands.
const fs=require('node:fs'),path=require('node:path'),os=require('node:os'),crypto=require('node:crypto');
const {spawnSync}=require('node:child_process');
const {isPrivate,openPlain,WINDOWS}=require('./private_files.js');
// Node.js takes the Windows profile for home; the toolkit's own files are in MSYS2's.
const HOME=WINDOWS&&process.env.HOME||os.homedir();
const STORAGE=WINDOWS?'windows-dpapi':'macos-keychain';
function accountName(name){if(typeof name!=='string'||!/^[-_A-Za-z0-9]{1,32}$/.test(name))throw Error('invalid-account-name');return name;}
function privateDirectory(dir){
 fs.mkdirSync(dir,{recursive:true,mode:0o700});const s=fs.lstatSync(dir);
 if(!s.isDirectory()||s.isSymbolicLink()||!isPrivate(s))throw Error('unsafe-credential-directory');
 return dir;
}
function marker(account){return path.join(privateDirectory(path.join(HOME,'.config/eufyctl/auth-accounts')),accountName(account)+'.json');}
function optedIn(account){
 const file=marker(account);if(!fs.existsSync(file))return false;
 const fd=openPlain(file);
 try{const s=fs.fstatSync(fd);if(!s.isFile()||!isPrivate(s)||s.size>1024)throw Error('invalid-credential-marker');
  const data=JSON.parse(fs.readFileSync(fd,'utf8'));if(data.schema!==1||data.account!==account)throw Error('invalid-credential-marker');return true;
 }finally{fs.closeSync(fd);}
}
function helper(){
 if(process.platform!=='darwin')throw Error('keychain-requires-macos');
 const dir=privateDirectory(path.join(os.homedir(),'.local/share/eufyctl/keychain'));
 const source=path.join(__dirname,'assets/keychain.swift'),digest=crypto.createHash('sha256').update(fs.readFileSync(source)).digest('hex');
 const binary=path.join(dir,'keychain'),receipt=path.join(dir,'build.json');
 if(fs.existsSync(binary)&&fs.existsSync(receipt)){
  const st=fs.lstatSync(binary);if(st.isSymbolicLink()||st.uid!==process.getuid()||(st.mode&0o022))throw Error('unsafe-keychain-helper');
  const r=JSON.parse(fs.readFileSync(receipt,'utf8'));
  if(r.source===digest&&r.binary===crypto.createHash('sha256').update(fs.readFileSync(binary)).digest('hex'))return binary;
 }
 const temp=path.join(dir,'build-'+crypto.randomUUID());
 const r=spawnSync('xcrun',['swiftc',source,'-o',temp,'-module-cache-path',path.join(dir,'module-cache')],{timeout:180000,encoding:'utf8',maxBuffer:1048576});
 if(r.status!==0){try{fs.unlinkSync(temp);}catch{}throw Error('keychain-helper-build-failed');}
 fs.chmodSync(temp,0o700);fs.renameSync(temp,binary);
 fs.writeFileSync(receipt,JSON.stringify({source:digest,binary:crypto.createHash('sha256').update(fs.readFileSync(binary)).digest('hex')}),{mode:0o600});
 return binary;
}
function request(action,account,payload,invoke=spawnSync,binary){
 accountName(account);
 // On Windows eufyctl builds the helper and names it; it shares one program with Bluetooth.
 const r=invoke(binary||(WINDOWS?process.env.EUFY_WINDOWS_HELPER:helper()),WINDOWS?['keys']:[],{input:JSON.stringify({action,account,...(payload?{payload}:{})}),
   encoding:'utf8',timeout:30000,maxBuffer:131072});
 let value;try{value=JSON.parse(r.stdout);}catch{throw Error('keychain-unavailable');}
 if(r.status!==0||value.ok!==true)throw Error('keychain-unavailable');
 return value;
}
function validateSaved(value,now=Date.now()){
 if(!value||value.schema!==1||!/^([A-Z]{2})$/.test(value.country)||typeof value.email!=='string'||!value.email||value.email.length>320||
    typeof value.token!=='string'||!value.token||value.token.length>8192||!Number.isSafeInteger(value.expires_at)||
    !value.persistent||typeof value.persistent!=='object'||Array.isArray(value.persistent)||
    JSON.stringify(value).length>65536||
    Object.keys(value).some(k=>!['schema','country','email','token','expires_at','persistent'].includes(k))||
    Object.keys(value.persistent).some(k=>!['user_id','email','nick_name','device_public_keys','clientPrivateKey','serverPublicKey'].includes(k)))throw Error('invalid-saved-session');
 return {...value,usable:value.expires_at>now+120000};
}
function read(account='default'){
 if(!optedIn(account))return null;
 const r=request('read',account);return r.found?validateSaved(r.payload):null;
}
function store(account,payload){
 validateSaved(payload);request('store',account,payload);
 const file=marker(account),temp=file+'.'+crypto.randomUUID();
 fs.writeFileSync(temp,JSON.stringify({schema:1,account,storage:STORAGE}),{flag:'wx',mode:0o600});fs.renameSync(temp,file);
}
function forget(account='default'){
 request('forget',account);const file=marker(account);if(fs.existsSync(file))fs.unlinkSync(file);
 return {account,forgotten:true,cloud_token_revoked:false,camera_credentials_changed:false};
}
function status(account='default'){
 if(!optedIn(account))return {account,saved:false,password_saved:false};
 return {account,saved:request('status',account).found===true,password_saved:false,storage:STORAGE};
}
module.exports={accountName,validateSaved,request,read,store,status,forget};
if(require.main===module){
 try{
  const [action,account='default']=process.argv.slice(2);
  if(process.argv.length>4||!['status','forget'].includes(action))throw Error('invalid-credential-action');
  console.log(JSON.stringify(action==='status'?status(account):forget(account)));
 }catch(e){const safe=new Set(['invalid-account-name','keychain-requires-macos','keychain-unavailable','unsafe-credential-directory','invalid-credential-marker','unsafe-keychain-helper','keychain-helper-build-failed','invalid-credential-action']);
  console.error(safe.has(e.message)?e.message:'credential-operation-failed');process.exitCode=1;}
}
