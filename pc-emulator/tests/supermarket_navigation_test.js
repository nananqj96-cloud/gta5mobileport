// Execute each dashboard's real launch and mounted functions in a minimal DOM-free context.
const fs = require('fs'), vm = require('vm'), assert = require('assert');
function extract(source, marker) {
  let start = source.indexOf(marker); assert(start >= 0, marker);
  let open = source.indexOf('{', start), depth = 0, quote = null, escape = false;
  for (let i = open; i < source.length; i++) {
    let c=source[i];
    if (quote) { if (escape) escape=false; else if(c==='\\') escape=true; else if(c===quote) quote=null; continue; }
    if (c==='"'||c==="'"||c==='`') {quote=c;continue}
    if (c==='{') depth++; else if(c==='}' && --depth===0) return source.slice(start,i+1);
  }
  throw Error('unclosed '+marker);
}
(async()=>{
 for(const name of ['ps5','xbox','viceos']) {
  const html=fs.readFileSync(`pc-emulator/web/${name}.html`,'utf8');
  const arr=html.match(/const GAMES = \[([\s\S]*?)\n  \];/); assert(arr);
  const games=vm.runInNewContext('['+arr[1]+']'); const market=games.find(g=>g.id==='supermarket');
  assert(market,`${name} has game in library`);assert.equal(games[2].id,'supermarket',`${name} makes game visible near front`);
  const win={location:{href:''}};
  const env={window:win,appState:{emulatedGame:'gta5',activeSection:'games',selectedIdx:2},state:{emulatedGame:'gta5'},st:{emulatedGame:'gta5'},getActiveList:()=>games};
  vm.createContext(env);
  const mounted=name==='viceos'?'isMounted':'isGameMounted'; vm.runInContext(extract(html,'function '+mounted+'('),env);assert(env[mounted]('supermarket'),name+' recognizes game as playable');
  const fn=name==='ps5'?'launchSelectedItem':'launchGame';vm.runInContext(extract(html,(name==='ps5'||name==='xbox'?'async ':'')+'function '+fn+'('),env);
  await env[fn](market);assert.equal(win.location.href,'/vbx/supermarket_menu_v2.html',name+' play opens game');
 }
 const server=fs.readFileSync('pc-emulator/src/local_server.h','utf8');
 assert(server.includes('path == "/vbx/supermarket_menu_v2.html"'));
 assert(server.includes('ServeEmbedded(client, "/vbx/supermarket_fire.html", headOnly, true)'), 'versioned route serves uncached embedded menu');
 const dev=fs.readFileSync('pc-emulator/web/devos.html','utf8');assert(dev.includes("location.href='/vbx/supermarket_menu_v2.html'"));
 console.log('PS5, Xbox, ViceOS and Dev Mode supermarket launch paths verified');
})().catch(e=>{console.error(e);process.exitCode=1});
