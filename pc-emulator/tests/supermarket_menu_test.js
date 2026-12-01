// Exercise the real menu controller without a renderer or external dependencies.
const fs = require('fs'), vm = require('vm'), assert = require('assert');
const html = fs.readFileSync('pc-emulator/web/supermarket_fire.html', 'utf8');
const script = html.split('<script>')[1].split('</script>')[0];
const ids = ['sensitivity','speed','fov','fire','invert','shadows','sensValue','speedValue','fovValue','menuState','menuTitle','play','overlay','loading','error','menuButton','homePanel','settingsPanel','openSettings','settingsBack','exit','restock','ps5Connect','ps5Status'];
let active, hidden=false, pad=null, nextFrame;
const nodes = Object.fromEntries(ids.map(id => [id, {id, style:{}, textContent:'', value:'', checked:false, disabled:id==='play', tagName:'BUTTON', type:'', focus(){active=this}, getClientRects(){return [1]}, classList:{add(c){if(id==='overlay'&&c==='hidden')hidden=true},remove(c){if(id==='overlay'&&c==='hidden')hidden=false}}, click(){if(this.onclick)this.onclick()}}]));
const document = {body:{classList:{add(){},remove(){}}},getElementById:id=>nodes[id], querySelectorAll:s=>s.includes('overlay')?[nodes.play,nodes.openSettings,nodes.exit]:[], get activeElement(){return active}, pointerLockElement:null};
const sandbox={document, navigator:{getGamepads:()=>pad?[pad]:[]}, localStorage:{getItem:()=>null,setItem(){}}, window:{addEventListener(){},dispatchEvent(){}}, Event:class {}, requestAnimationFrame:f=>{nextFrame=f}, setTimeout(){}, location:{href:''}};
vm.createContext(sandbox);vm.runInContext(script,sandbox);
assert.equal(sandbox.market.playing,false);assert.equal(hidden,false,'main menu is visible initially');
sandbox.market.loaded();assert.equal(nodes.play.textContent,'Play');
pad={buttons:Array.from({length:16},(_,i)=>({pressed:i===0})),axes:[0,0]};nextFrame(500);
assert.equal(sandbox.market.playing,false,'held launch button must not skip main menu');
pad.buttons[0].pressed=false;nextFrame(800);pad.buttons[0].pressed=true;nextFrame(1100);
assert.equal(sandbox.market.playing,true);assert.equal(hidden,true);
sandbox.market.pause();assert.equal(hidden,false);assert.equal(nodes.menuTitle.textContent,'Paused');assert.equal(nodes.play.textContent,'Resume');
nodes.openSettings.click();assert.equal(nodes.settingsPanel.style.display,'block');nodes.settingsBack.click();nodes.play.click();assert.equal(sandbox.market.playing,true);
console.log('supermarket main menu, controller release, pause, settings and resume verified');
