// Independent Three.js/three-vrm reference captures of the exact cached
// upstream sources used by practical_model_reference_wasm.py. Run with
// the existing Electron executable; dependencies live outside the checkout.
const { app, BrowserWindow } = require('electron');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const crypto = require('node:crypto');

const [reportPath, cache, output] = process.argv.slice(-3);
const versions = { three: '0.180.0', '@pixiv/three-vrm': '3.4.2', '@pixiv/three-vrm-animation': '3.4.2' };
const sha = (file) => crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
const moduleRoot = fs.realpathSync(path.join(cache, 'node_modules'));
const input = JSON.parse(fs.readFileSync(reportPath, 'utf8'));
const locked = JSON.parse(fs.readFileSync(path.join(__dirname, '../assets/models.lock.json'), 'utf8')).models;
const models = Object.entries(input.models).map(([name, entry]) => {
  if (!entry.nativePassed || locked[name]?.sha256 !== entry.source.sha256 ||
      sha(entry.source.path) !== entry.source.sha256) throw Error(`Invalid source: ${name}`);
  if (entry.animationSource && (locked['idle-talking'].sha256 !== entry.animationSource.sha256 ||
      sha(entry.animationSource.path) !== entry.animationSource.sha256)) throw Error(`Invalid animation: ${name}`);
  return { name, vrm: !!entry.animationSource, source: entry.source, animation: entry.animationSource,
    samples: Object.keys(entry.samples).map(Number) };
});
for (const [name, version] of Object.entries(versions)) {
  const pkg = JSON.parse(fs.readFileSync(path.join(moduleRoot, name, 'package.json'), 'utf8'));
  if (pkg.version !== version) throw Error(`Expected ${name} ${version}, got ${pkg.version}`);
}
const html = `<!doctype html><meta charset="utf-8"><script type="importmap">${JSON.stringify({imports:{
  three:'/modules/three/build/three.module.js', 'three/addons/':'/modules/three/examples/jsm/',
  '@pixiv/three-vrm':'/modules/@pixiv/three-vrm/lib/three-vrm.module.js',
  '@pixiv/three-vrm-animation':'/modules/@pixiv/three-vrm-animation/lib/three-vrm-animation.module.js'
}})}</script><script type="module">
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { VRMLoaderPlugin } from '@pixiv/three-vrm';
import { VRMAnimationLoaderPlugin, createVRMAnimationClip } from '@pixiv/three-vrm-animation';
window.captureReference = async function(model, time) {
  // Recreate the scene at every sample, so previous spring integration,
  // animation mixer state and expression updates cannot affect the result.
  const loader = new GLTFLoader();
  if (model.vrm) loader.register(parser => new VRMLoaderPlugin(parser));
  const gltf = await loader.loadAsync('/asset/' + model.name);
  const vrm = gltf.userData.vrm;
  if (model.vrm && !vrm) throw Error('VRM plugin did not load avatar');
  const root = vrm ? vrm.scene : gltf.scene;
  const wrapper = new THREE.Group();
  wrapper.add(root);
  const fox = model.name === 'fox';
  const center = fox ? .5 : .8;
  wrapper.scale.setScalar(fox ? .012 : 1);
  wrapper.rotation.y = THREE.MathUtils.degToRad(fox ? 45 : model.vrm ? 20 : 0);
  const scene = new THREE.Scene();
  scene.background = new THREE.Color('#20242c');
  scene.add(wrapper);
  scene.add(new THREE.HemisphereLight(0xffffff, 0xb0b0b0, .35));
  const light = new THREE.DirectionalLight(0xffffff, .65);
  light.position.set(0,0,1).applyEuler(new THREE.Euler(THREE.MathUtils.degToRad(-20), THREE.MathUtils.degToRad(-30),0));
  scene.add(light);
  const aspect = 1280/720, half = 2.1/2;
  const camera = new THREE.OrthographicCamera(-half*aspect,half*aspect,half,-half,.1,100);
  camera.position.set(0,center,5);
  camera.lookAt(0,center,0);
  let clip;
  if (vrm) {
    const motionLoader = new GLTFLoader();
    motionLoader.register(parser => new VRMAnimationLoaderPlugin(parser));
    const motion = await motionLoader.loadAsync('/motion/' + model.name);
    if (motion.userData.vrmAnimations?.length !== 1) throw Error('Expected one VRMA clip');
    clip = createVRMAnimationClip(motion.userData.vrmAnimations[0], vrm);
  } else {
    clip = fox ? THREE.AnimationClip.findByName(gltf.animations,'Run') : gltf.animations[0];
  }
  if (!clip) throw Error('Reference clip missing');
  const mixer = new THREE.AnimationMixer(root);
  mixer.clipAction(clip).play();
  mixer.setTime(time / 1000);
  if (vrm) {
    vrm.expressionManager.setValue('happy', .5);
    vrm.update(0);
    // Static scrub is neutral to spring velocity; keep the upstream sampled pose.
    vrm.springBoneManager?.reset();
    vrm.update(0);
  }
  const renderer = new THREE.WebGLRenderer({antialias:false, preserveDrawingBuffer:true});
  renderer.setSize(1280,720,false);
  renderer.outputColorSpace = THREE.SRGBColorSpace;
  renderer.toneMapping = THREE.NoToneMapping;
  renderer.render(scene,camera);
  const context = renderer.getContext();
  const info = context.getExtension('WEBGL_debug_renderer_info');
  const result = { png: renderer.domElement.toDataURL('image/png'), clip:clip.name,
    duration:clip.duration, renderer:info ? context.getParameter(info.UNMASKED_RENDERER_WEBGL) : context.getParameter(context.RENDERER),
    draws:renderer.info.render.calls, triangles:renderer.info.render.triangles };
  renderer.dispose(); renderer.forceContextLoss();
  return result;
};
</script>`;

async function main() {
  fs.mkdirSync(output, { recursive: true });
  const report = { versions, dependencyLockSha256: sha(path.join(cache,'package-lock.json')),
    nativeReportSha256: sha(reportPath), electron:process.versions.electron, models:{}, complete:false };
  const save = () => fs.writeFileSync(path.join(output,'report.json'),JSON.stringify(report,null,2)+'\n');
  const server = http.createServer((req,res) => {
    try {
      const url = new URL(req.url,'http://127.0.0.1');
      if (url.pathname === '/') { res.setHeader('Content-Type','text/html'); res.end(html); return; }
      let file;
      if (url.pathname.startsWith('/modules/')) {
        file = fs.realpathSync(path.join(moduleRoot, decodeURIComponent(url.pathname.slice(9))));
        if (!file.startsWith(moduleRoot+path.sep)) throw Error('Outside reference dependencies');
        res.setHeader('Content-Type','text/javascript');
      } else {
        const model = models.find(m => url.pathname === '/asset/'+m.name || url.pathname === '/motion/'+m.name);
        file = url.pathname.startsWith('/motion/') ? model?.animation?.path : model?.source?.path;
        if (!file) throw Error('Unknown reference asset');
        res.setHeader('Content-Type','application/octet-stream');
      }
      res.end(fs.readFileSync(file));
    } catch (err) { res.statusCode=404; res.end(String(err)); }
  });
  await new Promise(resolve => server.listen(0,'127.0.0.1',resolve));
  const window = new BrowserWindow({show:false, width:1280,height:720,
    webPreferences:{contextIsolation:true,nodeIntegration:false,sandbox:true,backgroundThrottling:false}});
  window.webContents.on('console-message', (event) => console.log('reference browser:', event.message));
  try {
    await window.loadURL('http://127.0.0.1:'+server.address().port+'/');
    for (const model of models) {
      const directory = path.join(output,model.name);
      fs.mkdirSync(directory,{recursive:true});
      const entry = report.models[model.name] = {sourceSha256:model.source.sha256,
        animationSha256:model.animation?.sha256, samples:{}};
      for (const time of [...model.samples, model.samples[0]]) {
        const result = await window.webContents.executeJavaScript('window.captureReference('+JSON.stringify({name:model.name,vrm:model.vrm})+','+time+')');
        const repeat = Object.hasOwn(entry.samples,time);
        const file = path.join(directory,repeat?'reference-repeat.png':'reference-'+time+'.png');
        fs.writeFileSync(file,Buffer.from(result.png.split(',')[1],'base64'));
        delete result.png;
        const sample = {...result,file:path.basename(file),sha256:sha(file)};
        if (repeat) { entry.repeat=sample; } else { entry.samples[time]=sample; }
        save();
        console.log(model.name,time,repeat?'repeat':'',result.draws,'draws');
      }
    }
    report.complete=true;
    save();
  } finally { window.destroy(); server.close(); }
}
app.commandLine.appendSwitch('use-gl','angle');
app.commandLine.appendSwitch('use-angle','swiftshader');
app.commandLine.appendSwitch('enable-unsafe-swiftshader');
app.whenReady().then(main).then(()=>app.exit(0)).catch(error=>{console.error(error);app.exit(1);});
