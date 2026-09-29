// Run the native harness first; this script checks glyphs and builds actual-frame previews.
import assert from 'node:assert/strict';
import {readFileSync, writeFileSync, mkdirSync} from 'node:fs';
import {resolve, dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {deflateSync} from 'node:zlib';
const dir=dirname(fileURLToPath(import.meta.url));
process.chdir(dir);
const scenarios=[['idle'],['ring'],['lock'],['unlock'],['unlatch'],['RTO'],['CM']];
const raw=readFileSync('frames.raw');
const frames=JSON.parse(readFileSync('frames-index.json','utf8')).map((f,i)=>({...f,pixels:raw.subarray(i*1024,(i+1)*1024).toString('base64')}));
assert.equal(raw.length,frames.length*1024,'Native capture byte count mismatch');
const results=scenarios.map(([scene])=>({scene,frames:frames.filter(f=>f.scene===scene).length,uniqueFrames:[0,1].map(bus=>new Set(frames.filter(f=>f.scene===scene).map(f=>Buffer.from(f.pixels,'base64').subarray(bus*512,(bus+1)*512).toString('base64'))).size)}));
for(const result of results)assert(result.uniqueFrames.every(n=>n>1),result.scene+' must animate both panels');
const output=resolve('output');mkdirSync(output,{recursive:true});
const source=readFileSync('../Ssd1306StatusDisplay.cpp','utf8');
const glyphs=source.match(/const char GLYPHS\[\] = "([^"]+)"/)[1];
const font=source.match(/const uint8_t GLYPH_DATA\[\]\[5\]\s*=\s*\{([\s\S]*?)\n\};/)[1].match(/0x[0-9a-f]+/gi).map(x=>parseInt(x,16));
const textPositions=new Map();
function hasText(panel,label,scale=1){
 const width=(label.length*6-1)*scale,height=7*scale,key=label+':'+scale;
 function matches(x,y){
  for(let c=0;c<label.length;++c)for(let column=0;column<5;++column)for(let row=0;row<7;++row){
   const bit=(font[glyphs.indexOf(label[c])*5+column]>>row)&1;
   for(let yy=0;yy<scale;++yy)for(let xx=0;xx<scale;++xx){const px=x+(c*6+column)*scale+xx,py=y+row*scale+yy;if(((panel[(py>>3)*128+px]>>(py&7))&1)!==bit)return false;}
  }
  return true;
 }
 const old=textPositions.get(key);if(old&&matches(...old))return true;
 for(let y=0;y<=32-height;++y)for(let x=0;x<=128-width;++x)if(matches(x,y)){textPositions.set(key,[x,y]);return true;}
 return false;
}
const statuses={idle:['ONLINE','LOCKED'],ring:['ONLINE','LOCKED'],lock:['ONLINE','LOCKING'],unlock:['ONLINE','UNLOCKING'],unlatch:['ONLINE','UNLATCHING'],RTO:['RTO ACTIVE','LOCKED'],CM:['CM ACTIVE','LOCKED']};
let readableFrames=0;
for(const frame of frames){
 const pixels=Buffer.from(frame.pixels,'base64');
 for(let bus=0;bus<2;++bus){
  const panel=pixels.subarray(bus*512,(bus+1)*512),title=bus?'NUKI LOCK':'NUKI OPENER',prefix=bus?'LOCK:':'OPEN:';
  assert(hasText(panel,title)||hasText(panel,prefix),`${frame.scene} ${frame.time}ms: panel ${bus} title unreadable`);
  if(frame.scene==='test')assert(hasText(panel,'SSD1306 TEST OK'),`Test message missing from panel ${bus}`);
  else if(frame.time>0){const status=statuses[frame.scene][bus];assert(hasText(panel,status)||hasText(panel,status,2),`${frame.scene} ${frame.time}ms: panel ${bus} status ${status} unreadable`);}
 }
 ++readableFrames;
}
writeFileSync(resolve(output,'frames.json'),JSON.stringify(frames));
writeFileSync(resolve(output,'results.json'),JSON.stringify({results,readableFrames,checks:['nonblank and animated on both screens','bitmap-verified labels and current status on both screens','duplicate and sub-frame timestamp','A0/C0 rotation','end old I2C bus before pin change','test message changes both panels','event at timestamp zero']},null,2));

function crc32(bytes) {let c=0xffffffff;for(const byte of bytes){c^=byte;for(let i=0;i<8;++i)c=(c>>>1)^((c&1)?0xedb88320:0);}return (c^0xffffffff)>>>0;}
function chunk(type,data){const name=Buffer.from(type);const size=Buffer.alloc(4);size.writeUInt32BE(data.length);const sum=Buffer.alloc(4);sum.writeUInt32BE(crc32(Buffer.concat([name,data])));return Buffer.concat([size,name,data,sum]);}
function png(pixels,width,height,path){const header=Buffer.alloc(13);header.writeUInt32BE(width);header.writeUInt32BE(height,4);header[8]=8;header[9]=2;const raw=Buffer.alloc((width*3+1)*height);for(let y=0;y<height;++y)pixels.copy(raw,y*(width*3+1)+1,y*width*3,(y+1)*width*3);writeFileSync(path,Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),chunk('IHDR',header),chunk('IDAT',deflateSync(raw)),chunk('IEND',Buffer.alloc(0))]));}
const scale=4, gap=6, cols=scenarios.length, rows=3;
const width=cols*132*scale,height=rows*(64+gap+8)*scale,rgb=Buffer.alloc(width*height*3,12);
for(let col=0;col<cols;++col)for(let row=0;row<rows;++row){
 const choices=frames.filter(f=>f.scene===scenarios[col][0]);const frame=choices[Math.min(choices.length-1,[8,Math.round((choices.length-1)*.4),Math.round((choices.length-1)*.7)][row])];const data=Buffer.from(frame.pixels,'base64');
 for(let bus=0;bus<2;++bus)for(let y=0;y<32;++y)for(let x=0;x<128;++x){const lit=(data[bus*512+(y>>3)*128+x]>>(y&7))&1;for(let sy=0;sy<scale;++sy)for(let sx=0;sx<scale;++sx){const xx=(col*132+x)*scale+sx,yy=(row*(64+gap+8)+bus*(32+gap)+y)*scale+sy,i=(yy*width+xx)*3;rgb[i]=lit?190:5;rgb[i+1]=lit?237:9;rgb[i+2]=lit?255:13;}}
}
png(rgb,width,height,resolve(output,'contact-sheet.png'));
for(let col=0;col<cols;++col){
 const cropWidth=132*scale,crop=Buffer.alloc(cropWidth*height*3);
 for(let y=0;y<height;++y)rgb.copy(crop,y*cropWidth*3,(y*width+col*cropWidth)*3,(y*width+(col+1)*cropWidth)*3);
 png(crop,cropWidth,height,resolve(output,`scene-${scenarios[col][0]}.png`));
}
const data=JSON.stringify(frames).replaceAll('<','\\u003c');
writeFileSync(resolve(output,'preview.html'),`<!doctype html><meta charset="utf-8"><title>Nuki OLED renderer</title><style>body{background:#080d12;color:#c8ddea;font:16px system-ui;margin:3em}button{background:#153247;color:inherit;padding:.7em 1em;border:1px solid #36576c;margin:.3em;border-radius:.5em}canvas{image-rendering:pixelated;width:768px;max-width:100%;background:#02080d;display:block;margin:2em 0}small{color:#8297a7}</style><h1>Nuki OLED · actual firmware frames</h1><p>Two 128×32 panels with a simulated 6-pixel bezel.</p><div id="buttons"></div><canvas width="128" height="70"></canvas><p id="status"></p><small>Captured from the C++ renderer. Playback samples at 25 fps; this is not an ESP32 performance measurement.</small><script>const frames=${data};let scene='ring',start=performance.now();const canvas=document.querySelector('canvas'),ctx=canvas.getContext('2d');for(const name of [...new Set(frames.map(f=>f.scene))]){const b=document.createElement('button');b.textContent=name;b.onclick=()=>{scene=name;start=performance.now()};document.querySelector('#buttons').append(b)}function draw(){const set=frames.filter(f=>f.scene===scene),f=set[Math.floor((performance.now()-start)/40)%set.length],bytes=Uint8Array.from(atob(f.pixels),c=>c.charCodeAt(0));ctx.fillStyle='#02080d';ctx.fillRect(0,0,128,70);ctx.fillStyle='#c1efff';for(let bus=0;bus<2;bus++)for(let y=0;y<32;y++)for(let x=0;x<128;x++)if(bytes[bus*512+(y>>3)*128+x]&(1<<(y&7)))ctx.fillRect(x,y+bus*38,1,1);document.querySelector('#status').textContent=scene+' · '+(f.time/1000).toFixed(2)+' s';requestAnimationFrame(draw)}draw()</script>`);
console.log(JSON.stringify({passed:true,results,output},null,2));
