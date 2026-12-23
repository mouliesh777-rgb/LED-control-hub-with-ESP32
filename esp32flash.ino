// ESP32 addressable LED controller with built-in website
// Board: ESP32 Dev Module   Library: "Adafruit NeoPixel"   LED data: GPIO 21

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <Preferences.h>
#include <Adafruit_NeoPixel.h>

// ====== EDIT THESE TWO LINES (2.4 GHz Wi-Fi only) ======
const char* WIFI_NAME = "Abi";
const char* WIFI_PASS = "abishek@2003";
// =======================================================

#define LED_PIN  21
#define MAX_LEDS 600
#define MAX_MILLIAMPS 4000            // set to about 80% of your 5V supply's rating

Adafruit_NeoPixel strip(200, LED_PIN, NEO_GRB + NEO_KHZ800);
WebServer server(80);
Preferences prefs;
WiFiUDP udp;                        // screen colours from the computer app
unsigned long lastStream = 0;

bool power = true;
int count = 200, bright = 60, speedVal = 50, effect = 0;
uint32_t color = 0xFF8030;
uint8_t level[MAX_LEDS];            // used by Twinkle and Fire
unsigned long lastFrame = 0, changedAt = 0;
uint32_t step = 0;
bool monitorMode = false;                  // true = show monitor colours
String path = "";                   // your sketch of the strip: "x,y;x,y;..."
String skip = "";                   // LEDs kept off, e.g. "1-4,198-210"
uint16_t idx[MAX_LEDS];             // the LEDs that are in use
int used = 0, findLed = 0;
int area = 0, backL = 1, backR = 100; // monitor: 0 = whole table, 1 = back edge only

void rebuild() {
  static bool off[MAX_LEDS];
  memset(off, 0, sizeof(off));
  const char* p = skip.c_str();
  while (*p) {
    char* end;
    long a = strtol(p, &end, 10), b = a;
    if (end == p) { p++; continue; }
    if (*end == '-') b = strtol(end + 1, &end, 10);
    for (long i = max(a, 1L); i <= min(b, (long)MAX_LEDS); i++) off[i - 1] = true;
    p = end;
  }
  used = 0;
  for (int i = 0; i < count; i++) if (!off[i]) idx[used++] = i;
}

const char PAGE[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>My LEDs</title><style>
:root{color-scheme:dark;--c:#ff8030}
body{font-family:system-ui,sans-serif;background:#17151f;color:#f3f1fa;max-width:440px;margin:auto;padding:20px}
#bar{height:14px;border-radius:7px;background:var(--c);box-shadow:0 0 28px var(--c)}
label{display:block;margin:22px 0 8px}
input[type=range]{width:100%;accent-color:var(--c)}
input[type=color]{width:100%;height:56px;border:0;background:none}
input[type=number]{width:90px;font-size:16px;padding:8px}
button{font-size:16px;padding:14px;border:2px solid #3a3650;border-radius:10px;background:#221f2e;color:inherit}
button.on{border-color:var(--c);background:#342f47}
#fx{display:grid;grid-template-columns:1fr 1fr;gap:8px}
#pw{width:100%;margin-top:26px}
#w{position:relative;width:min(280px,100%);aspect-ratio:1;margin:22px auto;border-radius:50%;touch-action:none;cursor:crosshair;
background:radial-gradient(closest-side,#fff,transparent),conic-gradient(red,#ff0,lime,cyan,blue,magenta,red)}
#dot{position:absolute;width:22px;height:22px;margin:-14px;border:3px solid #fff;border-radius:50%;box-shadow:0 0 0 2px #000;background:var(--c);pointer-events:none}
</style></head><body>
<h1>My LEDs</h1><div id="bar"></div>
<p id="msg" role="status" style="color:#ffb4a8">Connecting to the ESP32...</p>
<button id="pw"></button>
<p><button id="m0">Table glow (effects)</button> <button id="m1">Monitor</button></p>
<div id="mon"><p><button id="a0">Whole table</button> <button id="a1">Back only</button></p>
<p>Back edge: LED <input id="l" type="number" min="1" max="600"> (left) to <input id="r" type="number" min="1" max="600"> (right)</p></div>
<label>Brightness <output id="bv"></output></label><input id="b" type="range" min="1" max="255">
<div id="w" aria-label="Colour wheel"><div id="dot"></div></div>
<label>Colour</label><input id="c" type="color">
<label>Hue</label><input id="h" type="range" min="0" max="359" style="appearance:none;height:18px;border-radius:9px;background:linear-gradient(90deg,red,#ff0,lime,cyan,blue,magenta,red)">
<label>Colour strength (left is white)</label><input id="t" type="range" min="0" max="100">
<label>Colour code</label><input id="x" maxlength="7" size="9" style="font-size:16px;padding:8px">
<label>Effect</label><div id="fx"></div>
<label>Effect speed</label><input id="s" type="range" min="1" max="100">
<label>Number of LEDs</label><input id="n" type="number" min="1" max="600">
<label>LED map: tap or drag to turn LEDs off or on</label>
<svg id="map" viewBox="0 0 320 200" style="width:100%;touch-action:none;cursor:pointer"></svg>
<div id="which"></div>
<p><button id="draw">Draw my strip</button> <button id="clear">Remove sketch</button></p>
<label>LED numbers to keep off (such as 1-4,198-210)</label><input id="k" maxlength="400" style="width:100%;font-size:16px;padding:8px">
<label>Find an LED: lights only this number (0 to stop)</label><input id="f" type="number" min="0" max="600">
<script>
const $=i=>document.getElementById(i);
const names=["Solid","Rainbow","Chase","Colour wipe","Breathe","Twinkle","Comet","Fire"];
let st={},busy=false,queue={};
names.forEach((t,i)=>{const x=document.createElement("button");x.textContent=t;x.onclick=()=>set({e:i,m:0});$("fx").appendChild(x)});
// hue 0-359, strength 0-100 to "rrggbb"
function hex(h,s){return [5,3,1].map(n=>{const k=(n+h/60)%6;
 return Math.round(255*(1-s/100*Math.max(0,Math.min(k,4-k,1)))).toString(16).padStart(2,"0")}).join("")}
function sliders(c){
 const [r,g,b]=c.match(/../g).map(v=>parseInt(v,16)),m=Math.max(r,g,b),d=m-Math.min(r,g,b);
 if(d){const h=m==r?(g-b)/d:m==g?2+(b-r)/d:4+(r-g)/d;$("h").value=Math.round((h*60+360)%360)}
 $("t").value=m?Math.round(d/m*100):0;
}
// angle on the wheel is the hue, distance from the centre is the strength
function dot(){const a=$("h").value*Math.PI/180,d=$("t").value/2;
 $("dot").style.left=50+d*Math.sin(a)+"%";$("dot").style.top=50-d*Math.cos(a)+"%"}
function pick(e){const b=$("w").getBoundingClientRect(),x=e.clientX-b.left-b.width/2,y=e.clientY-b.top-b.height/2;
 $("h").value=Math.round((Math.atan2(x,-y)*180/Math.PI+360)%360)%360;
 $("t").value=Math.min(100,Math.round(Math.hypot(x,y)/(b.width/2)*100));
 set({c:hex(+$("h").value,+$("t").value),m:0})}
let offs=new Set(),painting=null,made=0;
function readOffs(k){offs=new Set();(k||"").split(",").forEach(t=>{const [a,b]=t.split("-").map(Number);
 for(let i=a;a&&i<=Math.min(b||a,600);i++)offs.add(i)})}
function writeOffs(){const a=[...offs].sort((x,y)=>x-y),out=[];
 for(let i=0;i<a.length;i++){let j=i;while(a[j+1]==a[j]+1)j++;out.push(i==j?a[i]:a[i]+"-"+a[j]);i=j}return out.join()}
// squares go round a 300 x 180 rectangle: up the left, across, down, back along the bottom
const rectangle=[[10,190],[10,10],[310,10],[310,190],[10,190]];
let drawing=false,pts=[];
const length=p=>p.slice(1).reduce((t,q,i)=>t+Math.hypot(q[0]-p[i][0],q[1]-p[i][1]),0);
function along(p,d){for(let i=1;i<p.length;i++){const a=p[i-1],b=p[i],l=Math.hypot(b[0]-a[0],b[1]-a[1]);
 if(d<=l&&l)return[a[0]+(b[0]-a[0])*d/l,a[1]+(b[1]-a[1])*d/l];d-=l}return p[p.length-1]}
function build(n){made=n+"|"+(st.d||"");
 const p=st.d?st.d.split(";").map(q=>q.split(",").map(Number)):rectangle,per=length(p),z=Math.max(3,Math.min(12,per/n-1));let h="";
 for(let i=0;i<n;i++){const [x,y]=along(p,(i+.5)*per/n);
  h+=`<rect data-n="${i+1}" x="${x-z/2}" y="${y-z/2}" width="${z}" height="${z}" stroke="#777" stroke-width=".5"/>`}
 $("map").innerHTML=h}
let colours="";
function paintMap(){[...$("map").children].forEach((q,i)=>q.setAttribute("fill",offs.has(i+1)?"none":"#"+(colours.substr(i*6,6)||"000000")))}
function touch(e){const q=document.elementFromPoint(e.clientX,e.clientY),n=q&&+q.dataset.n;if(!n)return;
 if(painting===null)painting=!offs.has(n);
 painting?offs.add(n):offs.delete(n);$("which").textContent="LED "+n+(painting?" off":" on");paintMap()}
function show(){
 if(!drawing){if(st.n&&st.n+"|"+(st.d||"")!=made)build(st.n);
  if(painting===null)readOffs(st.k);
  paintMap();}
 $("pw").textContent=st.p?"Turn off":"Turn on";
 $("b").value=st.b;$("bv").value=Math.round(st.b/255*100)+"%";
 $("c").value="#"+st.c;
 if(st.c&&!["h","t"].includes(document.activeElement.id))sliders(st.c);
 dot();
 if(document.activeElement!==$("x"))$("x").value="#"+st.c;$("s").value=st.s;
 if(document.activeElement!==$("n"))$("n").value=st.n;
 document.documentElement.style.setProperty("--c",st.p?"#"+st.c:"#3a3650");
 $("m0").className=st.m?"":"on";$("m1").className=st.m?"on":"";
 if(document.activeElement!==$("k"))$("k").value=st.k||"";
 if(document.activeElement!==$("f"))$("f").value=st.f||0;
 $("mon").hidden=!st.m;$("a0").className=st.a?"":"on";$("a1").className=st.a?"on":"";
 for(const i of ["l","r"])if(document.activeElement!==$(i))$(i).value=st[i]||"";
 [...$("fx").children].forEach((x,i)=>x.className=i==st.e?"on":"");
}
// one request at a time, so dragging a slider does not flood the ESP32
async function send(){
 if(busy)return;busy=true;
 const q=new URLSearchParams(queue);queue={};
 try{const r=await fetch("/api?"+q,{signal:AbortSignal.timeout(4000)});
  const j=await r.json();if(!Object.keys(queue).length){st=j;show()}$("msg").textContent=""}
 catch(e){$("msg").textContent="Can't reach the ESP32. Check that it is powered and on the same Wi-Fi."}
 busy=false;if(Object.keys(queue).length)send();
}
function set(o){Object.assign(queue,o);Object.assign(st,o);show();send()}
$("pw").onclick=()=>set({p:st.p?0:1});
$("b").oninput=e=>set({b:+e.target.value});
$("s").oninput=e=>set({s:+e.target.value});
$("c").oninput=e=>set({c:e.target.value.slice(1)});
$("h").oninput=$("t").oninput=e=>{if(e.target.id=="h"&&$("t").value==0)$("t").value=100;set({c:hex(+$("h").value,+$("t").value)})};
$("x").onchange=e=>{const v=e.target.value.replace("#","").toLowerCase();if(/^[0-9a-f]{6}$/.test(v))set({c:v});else $("msg").textContent="Enter 6 characters, such as #ff8800."};
$("w").onpointerdown=e=>{$("w").setPointerCapture(e.pointerId);pick(e)};
$("w").onpointermove=e=>{if($("w").hasPointerCapture(e.pointerId))pick(e)};
$("m0").onclick=()=>set({m:0});$("m1").onclick=()=>set({m:1});
$("a0").onclick=()=>set({a:0});$("a1").onclick=()=>set({a:1});
$("l").onchange=e=>set({l:+e.target.value});$("r").onchange=e=>set({r:+e.target.value});
$("k").onchange=e=>set({k:e.target.value});
$("f").onchange=e=>set({f:+e.target.value});
function sketch(e){const q=new DOMPoint(e.clientX,e.clientY).matrixTransform($("map").getScreenCTM().inverse()),
  x=Math.round(Math.max(0,Math.min(320,q.x))),y=Math.round(Math.max(0,Math.min(200,q.y))),l=pts[pts.length-1];
 if(!l||Math.hypot(x-l[0],y-l[1])>=4){pts.push([x,y]);
  $("map").innerHTML=`<polyline points="${pts.join(" ")}" fill="none" stroke="#fff" stroke-width="3"/><circle cx="${pts[0][0]}" cy="${pts[0][1]}" r="6" fill="#0c6"/>`}}
$("draw").onclick=()=>{
 if(!drawing){drawing=true;pts=[];$("map").innerHTML="";$("draw").textContent="Save sketch";
  $("which").textContent="Draw from the start of the strip (the data wire end) to its far end";return}
 drawing=false;$("draw").textContent="Draw my strip";made="";$("which").textContent="";
 const per=length(pts),m=Math.min(79,Math.ceil(per/8));
 if(per>20)set({d:Array.from({length:m+1},(_,i)=>along(pts,i*per/m).map(Math.round).join()).join(";")});else show()};
$("clear").onclick=()=>{drawing=false;$("draw").textContent="Draw my strip";made="";set({d:""})};
$("map").onpointerdown=e=>{if(drawing){$("map").setPointerCapture(e.pointerId);sketch(e);return}painting=null;$("map").setPointerCapture(e.pointerId);touch(e)};
$("map").onpointermove=e=>{if($("map").hasPointerCapture(e.pointerId))drawing?sketch(e):touch(e)};
$("map").onpointerup=$("map").onpointercancel=()=>{if(painting===null)return;const k=writeOffs();painting=null;
 if(k.length>400){$("msg").textContent="Too many separate gaps. Turn off longer runs instead.";readOffs(st.k);paintMap()}else set({k})};
let reading=false;
setInterval(async()=>{if(reading||busy||drawing||document.hidden)return;reading=true;
 try{colours=await (await fetch("/px",{signal:AbortSignal.timeout(3000)})).text();paintMap()}catch(e){}
 reading=false},1000);
$("n").onchange=e=>set({n:+e.target.value});
send();setInterval(()=>{if(!busy&&document.activeElement.tagName!="INPUT")send()},3000);
</script></body></html>
)HTML";

// Scale the chosen colour by 0..255
uint32_t dim(uint32_t c, int k) {
  return strip.Color(((c >> 16) & 255) * k / 255, ((c >> 8) & 255) * k / 255, (c & 255) * k / 255);
}

void limitAndShow() {
  // dim the whole frame if it would draw more than the limit (about 20 mA per colour channel)
  uint8_t* raw = strip.getPixels();
  uint32_t total = 0;
  for (int i = 0; i < count * 3; i++) total += raw[i];
  uint32_t mA = total * 20 / 255;
  if (mA > MAX_MILLIAMPS)
    for (int i = 0; i < count * 3; i++) raw[i] = (uint32_t)raw[i] * MAX_MILLIAMPS / mA;
  strip.show();
}

void drawFrame() {
  strip.setBrightness(bright);
  strip.clear();
  if (findLed > 0 && findLed <= count) {
    strip.setPixelColor(findLed - 1, 255, 255, 255);
  } else if (power) {
    for (int i = 0; i < used; i++) {
      uint32_t px = color;
      switch (effect) {
        case 1: px = strip.gamma32(strip.ColorHSV(step * 512 + i * 65536L / used)); break;
        case 2: px = ((i + step) % 3 == 0) ? color : 0; break;
        case 3: px = (i <= (int)(step % (used * 2))) && (i > (int)(step % (used * 2)) - used) ? color : 0; break;
        case 4: { int t = step * 4 % 512; px = dim(color, t < 256 ? t : 511 - t); break; }
        case 5:
          level[i] = level[i] > 12 ? level[i] - 12 : 0;
          if (random(100) < 3) level[i] = 255;
          px = dim(color, level[i]); break;
        case 6: { int d = (int)(step % used) - i; if (d < 0) d += used;
          px = d < 10 ? dim(color, 255 - d * 25) : 0; break; }
        case 7:
          level[i] = constrain((int)level[i] + (int)random(-40, 41), 60, 255);
          px = strip.Color(level[i], level[i] / 3, 0); break;
      }
      strip.setPixelColor(idx[i], px);
    }
  }
  limitAndShow();
}

void handleApi() {
  bool changed = server.args() > 0;
  if (server.hasArg("p")) power = server.arg("p").toInt();
  if (server.hasArg("b")) bright = constrain(server.arg("b").toInt(), 1, 255);
  if (server.hasArg("s")) speedVal = constrain(server.arg("s").toInt(), 1, 100);
  if (server.hasArg("e")) { effect = constrain(server.arg("e").toInt(), 0, 7); step = 0; memset(level, 0, sizeof(level)); }
  if (server.hasArg("c")) color = strtoul(server.arg("c").c_str(), nullptr, 16) & 0xFFFFFF;
  if (server.hasArg("n")) {
    strip.clear(); strip.show();               // switch off old pixels first
    count = constrain(server.arg("n").toInt(), 1, MAX_LEDS);
    strip.updateLength(count);
  }
  if (server.hasArg("k")) {
    skip = "";
    for (char ch : server.arg("k"))
      if ((isdigit(ch) || ch == ',' || ch == '-') && skip.length() < 400) skip += ch;
  }
  if (server.hasArg("d")) {
    path = "";
    for (char ch : server.arg("d"))
      if ((isdigit(ch) || ch == ',' || ch == ';') && path.length() < 700) path += ch;
  }
  if (server.hasArg("e") || server.hasArg("c")) monitorMode = false;
  if (server.hasArg("m")) monitorMode = server.arg("m").toInt();
  if (server.hasArg("f")) findLed = constrain(server.arg("f").toInt(), 0, MAX_LEDS);
  if (server.hasArg("a")) { area = server.arg("a").toInt() == 1; strip.clear(); }
  if (server.hasArg("l")) backL = constrain(server.arg("l").toInt(), 1, MAX_LEDS);
  if (server.hasArg("r")) backR = constrain(server.arg("r").toInt(), 1, MAX_LEDS);
  if (server.hasArg("n") || server.hasArg("k")) { rebuild(); strip.clear(); }
  if (changed) changedAt = millis();

  static char json[1500];
  snprintf(json, sizeof(json), "{\"p\":%d,\"b\":%d,\"s\":%d,\"e\":%d,\"n\":%d,\"c\":\"%06lx\",\"m\":%d,\"k\":\"%s\",\"f\":%d,\"d\":\"%s\",\"a\":%d,\"l\":%d,\"r\":%d}",
           power, bright, speedVal, effect, count, (unsigned long)color, monitorMode, skip.c_str(), findLed, path.c_str(), area, backL, backR);
  server.send(200, "application/json", json);
}

// packet: 'A' 'L', first LED (2 bytes), last-packet flag, then R G B for each LED
void readScreen() {
  static uint8_t buf[1300];
  while (udp.parsePacket()) {
    int len = udp.read(buf, sizeof(buf));
    if (len < 5 || buf[0] != 'A' || !monitorMode || findLed) continue;
    bool backPacket = buf[1] == 'B';
    if (backPacket != (area == 1) || (!backPacket && buf[1] != 'L')) continue;
    lastStream = millis();
    if (!power) { strip.clear(); strip.show(); continue; }
    strip.setBrightness(bright);
    if (backPacket) {                  // 'A' 'B' + colours across the top of the screen
      int n = (len - 2) / 3, lo = min(backL, backR), hi = max(backL, backR);
      strip.clear();
      for (int u = 0; u < used; u++) {
        int num = idx[u] + 1;
        if (num < lo || num > hi) continue;
        int k = hi > lo ? (num - backL) * (n - 1) / (backR - backL) : 0;
        uint8_t* c = buf + 2 + k * 3;
        strip.setPixelColor(idx[u], strip.gamma32(strip.Color(c[0], c[1], c[2])));
      }
      limitAndShow();
    } else {
      int first = buf[2] * 256 + buf[3];
      for (int i = 0; i < (len - 5) / 3 && first + i < used; i++) {
        uint8_t* c = buf + 5 + i * 3;
        strip.setPixelColor(idx[first + i], strip.gamma32(strip.Color(c[0], c[1], c[2])));
      }
      if (buf[4]) limitAndShow();
    }
  }
}

// current strip colours for the LED map, 6 hex characters per LED
void handlePixels() {
  String out;
  out.reserve(count * 6);
  char hex[7];
  for (int i = 0; i < count; i++) {
    snprintf(hex, sizeof(hex), "%06lx", (unsigned long)strip.getPixelColor(i));
    out += hex;
  }
  server.send(200, "text/plain", out);
}

void saveSettings() {
  prefs.putBool("p", power);
  prefs.putInt("b", bright);
  prefs.putInt("s", speedVal);
  prefs.putInt("e", effect);
  prefs.putInt("n", count);
  prefs.putUInt("c", color);
  prefs.putBool("m", monitorMode);
  prefs.putString("k", skip);
  prefs.putString("d", path);
  prefs.putInt("a", area);
  prefs.putInt("l", backL);
  prefs.putInt("r", backR);
}

void setup() {
  Serial.begin(115200);
  prefs.begin("leds", false);
  power = prefs.getBool("p", power);
  bright = prefs.getInt("b", bright);
  speedVal = prefs.getInt("s", speedVal);
  effect = prefs.getInt("e", effect);
  count = prefs.getInt("n", count);
  color = prefs.getUInt("c", color);

  monitorMode = prefs.getBool("m", monitorMode);
  skip = prefs.getString("k", skip);
  path = prefs.getString("d", path);
  area = prefs.getInt("a", area);
  backL = prefs.getInt("l", backL);
  backR = prefs.getInt("r", backR);

  strip.begin();
  strip.updateLength(count);
  rebuild();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_NAME, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) { delay(500); Serial.print("."); }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nOpen http://"); Serial.println(WiFi.localIP());
    if (MDNS.begin("myleds")) Serial.println("or http://myleds.local");
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("ESP32-LEDs", "12345678");     // backup hotspot
    Serial.println("\nWi-Fi failed. Join ESP32-LEDs (password 12345678), open http://192.168.4.1");
  }

  server.on("/", []() { server.send_P(200, "text/html", PAGE); });
  server.on("/api", handleApi);
  server.on("/px", handlePixels);
  server.begin();
  WiFi.setSleep(false);              // less delay
  udp.begin(4210);
}

void loop() {
  server.handleClient();
  readScreen();
  unsigned long now = millis();
  bool streaming = monitorMode && !findLed && lastStream && now - lastStream < 2000;
  if (!streaming && now - lastFrame >= (unsigned long)map(speedVal, 1, 100, 200, 15)) {
    lastFrame = now;
    drawFrame();
    step++;
  }
  // save 3 s after the last change, to spare the flash memory
  if (changedAt && now - changedAt > 3000) { saveSettings(); changedAt = 0; }
  delay(1);
}
