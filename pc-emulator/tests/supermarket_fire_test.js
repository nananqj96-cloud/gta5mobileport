// Smoke test the bundled upstream game with minimal Three.js and browser mocks.
const fs = require('fs'), vm = require('vm'), assert = require('assert');
const html = fs.readFileSync('pc-emulator/web/supermarket_fire.html', 'utf8');
assert(html.includes("from './three.module.min.js'"));
assert(!html.includes('https://unpkg.com'));
assert(fs.existsSync('pc-emulator/third_party/supermarket-shop-simulator/LICENSE'));
const script = html.split('<script type="module">')[1].split('</script>')[0]
  .replace(/import \* as THREE from [^;]+;/, '');
const handlers = {}, nodes = {}, frames = [];
for (const id of ['stats','hint','interact','move','look'])
  nodes[id] = {textContent:'', style:{}, classList:{add(){},remove(){}},
    querySelector(){return {style:{}}}, addEventListener(t,f){handlers[id+t]=f}};
let gamepads = [], hits = [];
class Object3D {
  constructor(){ this.position={x:0,y:0,z:0,set(x,y,z){this.x=x;this.y=y;this.z=z}};
    this.rotation={set(){}}; this.userData={}; this.visible=true;
    this.shadow={mapSize:{set(){}}}; }
  add(){} remove(){} updateProjectionMatrix(){}
}
class Renderer { constructor(){this.domElement={addEventListener(){},requestPointerLock(){}};this.shadowMap={}}
  setSize(){} setPixelRatio(){} render(){} }
class Raycaster { intersectObjects(){return hits} }
const THREE={Scene:Object3D, Color:Object3D, Fog:Object3D, PerspectiveCamera:Object3D,
 WebGLRenderer:Renderer, HemisphereLight:Object3D, DirectionalLight:Object3D,
 PointLight:Object3D, Mesh:Object3D, BoxGeometry:Object3D, MeshStandardMaterial:Object3D,
 Vector3:Object3D, Raycaster, Clock:class {getDelta(){return .016}},
 MathUtils:{clamp:(v,min,max)=>Math.max(min,Math.min(max,v))}};
const sandbox={THREE,document:{querySelector:s=>nodes[s.slice(1)],getElementById:id=>nodes[id],body:{appendChild(){}}},
 navigator:{getGamepads:()=>gamepads},addEventListener:(t,f)=>handlers[t]=f,
 requestAnimationFrame:f=>frames.push(f),setTimeout(){}, matchMedia:()=>({matches:false}),
 innerWidth:960,innerHeight:540,devicePixelRatio:1,performance:{now:()=>0},Math};
vm.createContext(sandbox); vm.runInContext(script,sandbox);
assert(frames.length>0, 'game loop initialized');
let item={visible:true,userData:{product:true,name:'Bread',price:50}};hits=[{object:item}];
handlers.keydown({key:'e',repeat:false}); assert.equal(item.visible,false);assert(nodes.stats.textContent.includes('$550'));
handlers.keydown({key:'e',repeat:false}); assert(nodes.stats.textContent.includes('$550'), 'cannot sell invisible product again');
item.visible=true; gamepads=[{axes:[0,0,0,0],buttons:[{pressed:true}]}];frames.shift()();
assert(nodes.stats.textContent.includes('$600'), 'gamepad Cross/A interacts');
vm.runInContext('ignite()', sandbox);
const burning = vm.runInContext('burning', sandbox); assert(burning, 'fire starts');
hits = [{object:burning}]; handlers.keydown({key:'e',repeat:false});
assert.equal(vm.runInContext('burning', sandbox), null, 'fire can be extinguished');
// Restocking charges once, restores products, and cannot charge for a full shelf.
vm.runInContext('products[0].visible=false; restock()', sandbox);
assert.equal(vm.runInContext('cash', sandbox), 480);
assert.equal(vm.runInContext('products[0].visible', sandbox), true);
vm.runInContext('restock()', sandbox);
assert.equal(vm.runInContext('cash', sandbox), 480);
// Movement changes the actual camera, not just the interface.
const before = vm.runInContext('camera.position.z', sandbox);
handlers.keydown({key:'w',repeat:false}); gamepads=[]; frames.shift()(); handlers.keyup({key:'w'});
assert(vm.runInContext('camera.position.z', sandbox) < before, 'W moves through the 3D world');
console.log('upstream game startup, movement, interaction, restocking, controller and fire smoke tests passed');
