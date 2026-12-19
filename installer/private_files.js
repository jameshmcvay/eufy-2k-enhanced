"use strict";
// Ownership and permission checks for the files that hold session secrets.
const fs=require('node:fs');
const WINDOWS=process.platform==='win32';
const KEYSTORE=WINDOWS?'Windows user encryption (DPAPI)':'macOS Keychain';
// Node.js for Windows sees neither owner nor permissions. There the Python side checks
// both, on the access lists that Windows enforces, before and after every use.
function isPrivate(st){return WINDOWS||(st.uid===process.getuid()&&!(st.mode&0o077));}
function openPlain(file){
 if(WINDOWS&&fs.lstatSync(file).isSymbolicLink())throw Error('unsafe-link');
 return fs.openSync(file,fs.constants.O_RDONLY|(fs.constants.O_NOFOLLOW||0));
}
module.exports={WINDOWS,KEYSTORE,isPrivate,openPlain};
