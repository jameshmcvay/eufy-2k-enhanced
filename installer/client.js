"use strict";
// Resolve only reviewed internals of the pinned dependency. Its exports map
// exposes package.json, but deliberately does not expose build/* subpaths.
const path=require('node:path');
const allowed=new Set(['logging.js','http/api.js','p2p/session.js','p2p/types.js']);
function clientPath(file){
 if(!allowed.has(file))throw Error('unreviewed-client-module');
 let manifest;
 try{manifest=require.resolve('eufy-security-client/package.json');}
 catch{throw Error('client-dependency-unavailable');}
 if(require(manifest).version!=='3.8.0')throw Error('unreviewed-client-version');
 return path.join(path.dirname(manifest),'build',file);
}
function loadCloudClient(){
 try{
  const logging=require(clientPath('logging.js'));
  logging.setLoggingLevel('all',logging.LogLevel.Off);
  return require(clientPath('http/api.js'));
 }catch(e){
  if(e.message==='unreviewed-client-version')throw e;
  throw Error('client-dependency-unavailable');
 }
}
module.exports={clientPath,loadCloudClient};
