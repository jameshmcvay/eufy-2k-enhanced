'use strict';
// Dedicated muxer pipe, never mixed with FFmpeg's concurrent diagnostic logs.
// Checksums and payload sizes are discarded; only timing/counts are returned.
class FrameCrc {
  constructor(){this.bases=new Map();this.rates=new Map();}
  parse(line){
    if(!line.trim())return null;
    let m=/^#tb (\d+): (\d+)\/(\d+)\s*$/.exec(line);
    if(m){
      const [id,num,den]=m.slice(1).map(Number);
      if(id>1||!Number.isSafeInteger(num)||!Number.isSafeInteger(den)||num<1||den<1)throw Error('invalid time base');
      this.bases.set(id,{num,den});return null;
    }
    m=/^#sample_rate (\d+): (\d+)\s*$/.exec(line);
    if(m){const id=Number(m[1]),rate=Number(m[2]);if(id>1||!Number.isSafeInteger(rate)||rate<1)throw Error('invalid sample rate');this.rates.set(id,rate);return null;}
    if(line.startsWith('#'))return null;
    m=/^\s*(\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*0x[0-9a-f]+(?:\s*,.*)?\s*$/i.exec(line);
    if(!m)throw Error('invalid frame record');
    const [id,dts,pts,duration,size]=m.slice(1).map(Number),base=this.bases.get(id);
    if(!base||id>1||![dts,pts,duration,size].every(Number.isSafeInteger))throw Error('invalid frame timing');
    if(!Number.isSafeInteger(pts*base.num))throw Error('timestamp overflow');
    const seconds=pts*base.num/base.den;
    if(!Number.isFinite(seconds))throw Error('invalid timestamp');
    let samples=null;
    if(this.rates.has(id)){
      const scaled=duration*base.num*this.rates.get(id);
      if(!Number.isSafeInteger(scaled))throw Error('audio duration overflow');
      samples=scaled/base.den;
      if(!Number.isSafeInteger(samples)||samples<=0)throw Error('invalid audio duration');
    }
    return {stream:id,ptsSeconds:seconds,samples};
  }
}
module.exports={FrameCrc};
