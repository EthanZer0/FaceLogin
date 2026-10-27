// Non-visual browser integration: production CSP + production JPEG decoder, synthetic images only.
import { createRequire } from "node:module";
import { readFile, writeFile } from "node:fs/promises";
import { createServer } from "node:http";
import { fileURLToPath } from "node:url";
import { dirname, resolve } from "node:path";
import assert from "node:assert/strict";
const root=resolve(dirname(fileURLToPath(import.meta.url)),"..");
const require=createRequire(import.meta.url);
const {chromium}=require(process.env.FACELOGIN_PLAYWRIGHT_PATH||"playwright-core");
const ts=require(resolve(root,"web/node_modules/typescript"));
const fixture=JSON.parse(await readFile(process.argv[2],"utf8"));
const html=await readFile(resolve(root,"web/dist/index.html"),"utf8");
const tag=html.match(/<meta\b[^>]*http-equiv=["']Content-Security-Policy["'][^>]*>/i)?.[0];
assert(tag,"Production CSP meta is required");
const policy=tag.match(/content="([^"]+)"/)?.[1];
assert(policy?.includes("img-src 'self' blob: data:"));
assert(policy.includes("connect-src 'none'"));
assert(!policy.match(/(?:default-src|script-src)[^;]*data:/));
const renderer=ts.transpileModule(await readFile(resolve(root,"web/src/preview-renderer.ts"),"utf8"),{compilerOptions:{target:ts.ScriptTarget.ES2022,module:ts.ModuleKind.ES2022}}).outputText;
const script=`import {LatestImageRenderer,decodePreviewImage} from '/renderer.js';
const fixture=${JSON.stringify(fixture)};
window.violations=[];
document.addEventListener('securitypolicyviolation',event=>window.violations.push(event.effectiveDirective));
const params=new URLSearchParams(location.search);
const source=params.get('image')==='invalid'?'data:image/jpeg;base64,AAAA':fixture[params.get('image')];
const renderer=new LatestImageRenderer(decodePreviewImage,async(url)=>{
 const picture=document.getElementById('preview');picture.src=url;await picture.decode();
 document.getElementById('placeholder').hidden=true;
 document.body.dataset.width=picture.naturalWidth;document.body.dataset.height=picture.naturalHeight;
 document.body.dataset.result='visible';
},reason=>{document.body.dataset.error=reason.message;document.body.dataset.result='failed';});
renderer.push(source,{});`;
const server=createServer((request,response)=>{
 const path=new URL(request.url,"http://localhost");
 response.setHeader("Cache-Control","no-store");
 if(path.pathname==="/renderer.js"){response.setHeader("Content-Type","text/javascript");response.end(renderer);return;}
 if(path.pathname==="/fixture.js"){response.setHeader("Content-Type","text/javascript");response.end(script);return;}
 const currentTag=path.searchParams.get("old")==="1"?tag.replace("blob: data:","blob:"):tag;
 response.setHeader("Content-Type","text/html");response.end(`<!doctype html><head>${currentTag}</head><body><div id="placeholder">loading</div><img id="preview"><script type="module" src="/fixture.js"></script></body>`);
});
await new Promise(resolve=>server.listen(0,"127.0.0.1",resolve));
const origin=`http://127.0.0.1:${server.address().port}`;
let browser;
try{
 browser=await chromium.launch({channel:"msedge",headless:true,args:["--disable-background-networking","--disable-component-update"]});
 const context=await browser.newContext({permissions:[],serviceWorkers:"block"});
 await context.route("**/*",route=>route.request().url().startsWith(origin+"/")?route.continue():route.abort());
 const results=[];
 for(const [name,path,expected,width,height] of [
  ["old_policy_blocks_jpeg","/?old=1&image=landscape","failed",0,0],
  ["production_policy_landscape","/?image=landscape","visible",64,36],
  ["production_policy_portrait","/?image=portrait","visible",36,64],
  ["decode_failure_is_reported","/?image=invalid","failed",0,0]
 ]){
  const page=await context.newPage();await page.goto(origin+path);
  await page.waitForFunction(()=>!!document.body.dataset.result,{},{timeout:10000});
  const result=await page.evaluate(()=>({result:document.body.dataset.result,error:document.body.dataset.error,width:Number(document.body.dataset.width||0),height:Number(document.body.dataset.height||0),violations:window.violations,placeholderHidden:document.getElementById('placeholder').hidden}));
  assert.equal(result.result,expected,name);assert.equal(result.width,width,name);assert.equal(result.height,height,name);
  if(name==="old_policy_blocks_jpeg")assert(result.violations.includes("img-src"));
  if(expected==="visible"){assert.equal(result.placeholderHidden,true);assert(!result.violations.includes("img-src"));}
  else assert.equal(result.error,"camera.previewDecodeFailed");
  results.push({name,...result,passed:true});await page.close();
 }
 const report={browser:"Microsoft Edge (headless)",version:browser.version(),camera_used:false,screenshots_taken:false,production_policy:policy,tests:results};
 await writeFile(resolve(root,"out/preview-csp-browser.json"),JSON.stringify(report,null,2)+"\n");
 console.log(JSON.stringify(report,null,2));
}finally{if(browser)await browser.close();await new Promise(resolve=>server.close(resolve));}
