// =============================================================================
// NEON Adaptive PBR 3D Viewport (WebGL2 -> WebGL1 -> Canvas 2D fallback)
// Runs smoothly on NVIDIA, AMD, Intel integrated, Apple Silicon, older GPUs,
// and headless/software environments without external dependencies.
// =============================================================================
(function () {
  const ATMOSPHERES = {
    golden_hour: {
      skyTop: [0.06, 0.16, 0.42],
      skyBottom: [0.76, 0.49, 0.34],
      sunDir: [-0.56, 0.42, 0.71],
      sunColor: [1.0, 0.76, 0.50],
      sunIntensity: 2.55,
      ambient: [0.16, 0.17, 0.25],
      fog: [0.64, 0.46, 0.36],
      fogDensity: 0.012,
    },
    high_noon: {
      skyTop: [0.09, 0.25, 0.58],
      skyBottom: [0.50, 0.65, 0.84],
      sunDir: [-0.36, 0.86, 0.36],
      sunColor: [1.0, 0.97, 0.92],
      sunIntensity: 2.35,
      ambient: [0.20, 0.24, 0.32],
      fog: [0.48, 0.60, 0.76],
      fogDensity: 0.008,
    },
    cyber_dusk: {
      skyTop: [0.03, 0.04, 0.14],
      skyBottom: [0.44, 0.17, 0.40],
      sunDir: [0.62, 0.26, -0.74],
      sunColor: [1.0, 0.44, 0.70],
      sunIntensity: 2.15,
      ambient: [0.09, 0.11, 0.24],
      fog: [0.22, 0.12, 0.28],
      fogDensity: 0.016,
    },
    midnight: {
      skyTop: [0.01, 0.02, 0.06],
      skyBottom: [0.07, 0.11, 0.20],
      sunDir: [-0.40, 0.68, -0.61],
      sunColor: [0.62, 0.76, 1.0],
      sunIntensity: 1.25,
      ambient: [0.05, 0.07, 0.13],
      fog: [0.05, 0.08, 0.16],
      fogDensity: 0.018,
    },
  }

  function norm3(v) {
    const l = Math.hypot(v[0], v[1], v[2]) || 1
    return [v[0] / l, v[1] / l, v[2] / l]
  }
  function sub3(a, b) { return [a[0] - b[0], a[1] - b[1], a[2] - b[2]] }
  function cross3(a, b) {
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
  }
  function dot3(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] }

  function perspective(fovRad, aspect, near, far) {
    const f = 1 / Math.tan(fovRad * 0.5)
    const nf = 1 / (near - far)
    return new Float32Array([
      f / aspect, 0, 0, 0,
      0, f, 0, 0,
      0, 0, (far + near) * nf, -1,
      0, 0, 2 * far * near * nf, 0,
    ])
  }

  function lookAt(eye, target, up) {
    const z = norm3(sub3(eye, target))
    const x = norm3(cross3(up, z))
    const y = cross3(z, x)
    return new Float32Array([
      x[0], y[0], z[0], 0,
      x[1], y[1], z[1], 0,
      x[2], y[2], z[2], 0,
      -dot3(x, eye), -dot3(y, eye), -dot3(z, eye), 1,
    ])
  }

  function mulMat4(a, b) {
    const out = new Float32Array(16)
    for (let c = 0; c < 4; c++) {
      for (let r = 0; r < 4; r++) {
        out[c * 4 + r] =
          a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3]
      }
    }
    return out
  }

  function modelMat(pos, scale) {
    return new Float32Array([
      scale[0], 0, 0, 0,
      0, scale[1], 0, 0,
      0, 0, scale[2], 0,
      pos[0], pos[1], pos[2], 1,
    ])
  }

  function createProgram(gl, vsSrc, fsSrc) {
    const compile = (type, src) => {
      const s = gl.createShader(type)
      gl.shaderSource(s, src)
      gl.compileShader(s)
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) {
        const msg = gl.getShaderInfoLog(s)
        gl.deleteShader(s)
        throw new Error(msg)
      }
      return s
    }
    const p = gl.createProgram()
    const vs = compile(gl.VERTEX_SHADER, vsSrc)
    const fs = compile(gl.FRAGMENT_SHADER, fsSrc)
    gl.attachShader(p, vs)
    gl.attachShader(p, fs)
    gl.linkProgram(p)
    gl.deleteShader(vs)
    gl.deleteShader(fs)
    if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
      const msg = gl.getProgramInfoLog(p)
      gl.deleteProgram(p)
      throw new Error(msg)
    }
    return p
  }

  const SKY_VS = `
    attribute vec2 aPos;
    varying vec2 vNdc;
    void main() {
      vNdc = aPos;
      gl_Position = vec4(aPos, 0.9999, 1.0);
    }
  `
  const SKY_FS = `
    precision highp float;
    varying vec2 vNdc;
    uniform vec3 uForward, uRight, uUp;
    uniform float uTanHalfFov, uAspect, uTime, uClouds;
    uniform vec3 uSkyTop, uSkyBottom, uSunDir, uSunColor, uAmbient;

    float hash(vec2 p) {
      return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
    }
    float noise(vec2 p) {
      vec2 i = floor(p);
      vec2 f = fract(p);
      f = f * f * (3.0 - 2.0 * f);
      return mix(
        mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),
        mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x),
        f.y
      );
    }
    float fbm(vec2 p) {
      float v = 0.0;
      float a = 0.5;
      for (int i = 0; i < 4; i++) {
        v += a * noise(p);
        p = p * 2.03 + vec2(17.1, -11.3);
        a *= 0.5;
      }
      return v;
    }
    vec3 aces(vec3 x) {
      return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    }
    void main() {
      vec3 dir = normalize(uForward + uRight * (vNdc.x * uTanHalfFov * uAspect) + uUp * (vNdc.y * uTanHalfFov));
      float sunDot = max(dot(dir, uSunDir), 0.0);
      vec3 col;
      if (dir.y < 0.0) {
        float t = sqrt(clamp(-dir.y * 2.6, 0.0, 1.0));
        col = mix(uSkyBottom * 0.62, uAmbient * 0.55, t);
      } else {
        float elev = pow(clamp(dir.y, 0.0, 1.0), 0.55);
        col = mix(uSkyBottom, uSkyTop, elev);
        float mie = pow(sunDot, 10.0) * 0.35 + pow(sunDot, 64.0) * 0.85 + pow(1.0 - dir.y, 4.0) * sunDot * sunDot * 0.45;
        float disk = pow(clamp((sunDot - 0.9982) / 0.0017, 0.0, 1.0), 2.0) * 4.5;
        col += uSunColor * (mie * 0.6 + disk);
        if (uClouds > 0.5 && dir.y > 0.03) {
          float proj = 1.0 / (dir.y + 0.14);
          vec2 uv = dir.xz * proj * 1.15 + vec2(uTime * 0.012, -uTime * 0.006);
          float d = fbm(uv) * 0.72 + fbm(uv * 2.1 + 5.2) * 0.28;
          float fade = clamp((dir.y - 0.03) / 0.22, 0.0, 1.0);
          float cov = clamp((d - 0.47) / 0.30, 0.0, 1.0) * fade;
          if (cov > 0.001) {
            float sunStep = fbm(uv + uSunDir.xz * 0.22);
            float lit = clamp(0.45 + 0.85 * (0.55 - sunStep + sunDot * 0.45), 0.2, 1.35);
            float rim = pow(sunDot, 8.0) * 0.85 * (1.0 - cov * 0.6);
            vec3 cloudCol = (uAmbient * 1.9 + uSunColor * 0.75) * lit + uSunColor * rim * 0.4;
            col = mix(col, cloudCol, cov * 0.72);
          }
        }
      }
      col = aces(col * 0.82);
      col = pow(col, vec3(1.0 / 2.2));
      gl_FragColor = vec4(col, 1.0);
    }
  `

  const PBR_VS = `
    attribute vec3 aPos;
    attribute vec3 aNormal;
    uniform mat4 uMVP;
    uniform mat4 uModel;
    varying vec3 vWorldPos;
    varying vec3 vNormal;
    void main() {
      vec4 wp = uModel * vec4(aPos, 1.0);
      vWorldPos = wp.xyz;
      vNormal = normalize(mat3(uModel) * aNormal);
      gl_Position = uMVP * vec4(aPos, 1.0);
    }
  `
  const PBR_FS = `
    precision highp float;
    varying vec3 vWorldPos;
    varying vec3 vNormal;
    uniform vec3 uEye, uSunDir, uSunColor, uAmbient, uSkyTop, uSkyBottom, uFogColor;
    uniform float uSunIntensity, uFogDensity;
    uniform vec3 uAlbedo;
    uniform float uRoughness, uMetallic, uEmissive, uSelected;
    const float PI = 3.14159265359;

    vec3 aces(vec3 x) {
      return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    }
    void main() {
      vec3 N = normalize(vNormal);
      vec3 V = normalize(uEye - vWorldPos);
      vec3 L = normalize(uSunDir);
      vec3 H = normalize(L + V);
      float NdotL = max(dot(N, L), 0.0);
      float NdotV = max(dot(N, V), 0.001);
      float NdotH = max(dot(N, H), 0.0);
      float VdotH = max(dot(V, H), 0.0);
      float r = clamp(uRoughness, 0.05, 1.0);
      float a2 = r * r * r * r;
      float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
      float D = a2 / max(PI * d * d, 0.0001);
      float k = (r + 1.0) * (r + 1.0) * 0.125;
      float G = (NdotV / (NdotV * (1.0 - k) + k)) * (NdotL / (NdotL * (1.0 - k) + k));
      vec3 F0 = mix(vec3(0.04), uAlbedo, uMetallic);
      vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
      vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 0.001);
      vec3 kD = (1.0 - F) * (1.0 - uMetallic);
      vec3 direct = (kD * uAlbedo / PI + spec) * uSunColor * uSunIntensity * NdotL;

      float hemi = 0.5 * N.y + 0.5;
      vec3 skyHemi = uAmbient * (1.35 + 1.75 * hemi) + uSunColor * uSunIntensity * 0.06 * (1.0 - hemi);
      vec3 refl = reflect(-V, N);
      vec3 env = refl.y >= 0.0
        ? mix(uSkyBottom, uSkyTop * 1.4, sqrt(clamp(refl.y, 0.0, 1.0)))
        : mix(uSkyBottom * 0.55, uAmbient * 0.8, sqrt(clamp(-refl.y, 0.0, 1.0)));
      float sunGlint = pow(max(dot(refl, L), 0.0), mix(64.0, 4.0, r)) * (1.0 - r * 0.7);
      env += uSunColor * sunGlint * 0.85;
      vec3 envF = F0 + (max(vec3(1.0 - r), F0) - F0) * pow(1.0 - NdotV, 5.0);
      vec3 indirect = uAlbedo * skyHemi * (1.0 - uMetallic) + env * envF * (1.0 - 0.35 * r);

      vec3 col = direct + indirect + uAlbedo * uEmissive * 1.6;
      if (uSelected > 0.5) {
        float rim = pow(1.0 - NdotV, 2.6);
        col += vec3(0.22, 0.85, 1.0) * (0.12 + 0.95 * rim);
      }
      float dist = length(uEye - vWorldPos);
      float fog = clamp(1.0 - exp(-uFogDensity * dist * 1.15), 0.0, 1.0);
      col = mix(col, uFogColor, fog);
      col = aces(col * 0.84);
      col = pow(col, vec3(1.0 / 2.2));
      gl_FragColor = vec4(col, 1.0);
    }
  `

  const LINE_VS = `
    attribute vec3 aPos;
    attribute vec3 aCol;
    uniform mat4 uVP;
    varying vec3 vCol;
    varying vec3 vWorld;
    void main() {
      vCol = aCol;
      vWorld = aPos;
      gl_Position = uVP * vec4(aPos, 1.0);
    }
  `
  const LINE_FS = `
    precision highp float;
    varying vec3 vCol;
    varying vec3 vWorld;
    uniform vec3 uEye;
    uniform float uFade;
    void main() {
      float d = length(vWorld - uEye);
      float alpha = uFade > 0.5 ? clamp(1.0 - d / 38.0, 0.0, 1.0) * 0.85 : 1.0;
      gl_FragColor = vec4(vCol, alpha);
    }
  `

  function createCubeData() {
    const P = [
      // +Z
      [-0.5,-0.5, 0.5, 0,0,1], [ 0.5,-0.5, 0.5, 0,0,1], [ 0.5, 0.5, 0.5, 0,0,1],
      [-0.5,-0.5, 0.5, 0,0,1], [ 0.5, 0.5, 0.5, 0,0,1], [-0.5, 0.5, 0.5, 0,0,1],
      // -Z
      [ 0.5,-0.5,-0.5, 0,0,-1], [-0.5,-0.5,-0.5, 0,0,-1], [-0.5, 0.5,-0.5, 0,0,-1],
      [ 0.5,-0.5,-0.5, 0,0,-1], [-0.5, 0.5,-0.5, 0,0,-1], [ 0.5, 0.5,-0.5, 0,0,-1],
      // +X
      [ 0.5,-0.5, 0.5, 1,0,0], [ 0.5,-0.5,-0.5, 1,0,0], [ 0.5, 0.5,-0.5, 1,0,0],
      [ 0.5,-0.5, 0.5, 1,0,0], [ 0.5, 0.5,-0.5, 1,0,0], [ 0.5, 0.5, 0.5, 1,0,0],
      // -X
      [-0.5,-0.5,-0.5,-1,0,0], [-0.5,-0.5, 0.5,-1,0,0], [-0.5, 0.5, 0.5,-1,0,0],
      [-0.5,-0.5,-0.5,-1,0,0], [-0.5, 0.5, 0.5,-1,0,0], [-0.5, 0.5,-0.5,-1,0,0],
      // +Y
      [-0.5, 0.5, 0.5, 0,1,0], [ 0.5, 0.5, 0.5, 0,1,0], [ 0.5, 0.5,-0.5, 0,1,0],
      [-0.5, 0.5, 0.5, 0,1,0], [ 0.5, 0.5,-0.5, 0,1,0], [-0.5, 0.5,-0.5, 0,1,0],
      // -Y
      [-0.5,-0.5,-0.5, 0,-1,0], [ 0.5,-0.5,-0.5, 0,-1,0], [ 0.5,-0.5, 0.5, 0,-1,0],
      [-0.5,-0.5,-0.5, 0,-1,0], [ 0.5,-0.5, 0.5, 0,-1,0], [-0.5,-0.5, 0.5, 0,-1,0],
    ]
    return new Float32Array(P.flat())
  }

  function createGridData(half = 28, step = 1) {
    const out = []
    for (let i = -half; i <= half; i += step) {
      const major = i % 4 === 0
      if (i === 0) {
        // Red X axis and blue Z axis
        out.push(-half, 0, 0, 0.92, 0.25, 0.28, half, 0, 0, 0.92, 0.25, 0.28)
        out.push(0, 0, -half, 0.24, 0.56, 0.98, 0, 0, half, 0.24, 0.56, 0.98)
      } else {
        const c = major ? 0.34 : 0.20
        out.push(i, 0, -half, c, c + 0.03, c + 0.07, i, 0, half, c, c + 0.03, c + 0.07)
        out.push(-half, 0, i, c, c + 0.03, c + 0.07, half, 0, i, c, c + 0.03, c + 0.07)
      }
    }
    return new Float32Array(out)
  }

  function createNeonViewport(canvas) {
    let gl = null
    let backend = '2D Fallback'
    let gpuName = 'Software'
    let lost = false
    const opts = { alpha: false, antialias: true, powerPreference: 'high-performance', failIfMajorPerformanceCaveat: false }

    try {
      gl = canvas.getContext('webgl2', opts)
      if (gl) backend = 'WebGL2'
      else {
        gl = canvas.getContext('webgl', opts) || canvas.getContext('experimental-webgl', opts)
        if (gl) backend = 'WebGL1'
      }
    } catch {
      gl = null
    }

    if (!gl) return null

    try {
      const dbg = gl.getExtension('WEBGL_debug_renderer_info')
      if (dbg) {
        const raw = gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) || ''
        gpuName = raw.replace(/ANGLE \(|\)|Direct3D11.*|vs_\d.*/g, '').trim() || backend
      } else {
        gpuName = gl.getParameter(gl.RENDERER) || backend
      }
    } catch {
      gpuName = backend
    }

    let skyProg, pbrProg, lineProg, quadBuf, cubeBuf, gridBuf, gizmoBuf, gridCount
    try {
      skyProg = createProgram(gl, SKY_VS, SKY_FS)
      pbrProg = createProgram(gl, PBR_VS, PBR_FS)
      lineProg = createProgram(gl, LINE_VS, LINE_FS)

      quadBuf = gl.createBuffer()
      gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf)
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1,-1, 1,-1, -1,1, 1,1]), gl.STATIC_DRAW)

      cubeBuf = gl.createBuffer()
      gl.bindBuffer(gl.ARRAY_BUFFER, cubeBuf)
      gl.bufferData(gl.ARRAY_BUFFER, createCubeData(), gl.STATIC_DRAW)

      const grid = createGridData(28, 1)
      gridCount = grid.length / 6
      gridBuf = gl.createBuffer()
      gl.bindBuffer(gl.ARRAY_BUFFER, gridBuf)
      gl.bufferData(gl.ARRAY_BUFFER, grid, gl.STATIC_DRAW)

      gizmoBuf = gl.createBuffer()
      gl.bindBuffer(gl.ARRAY_BUFFER, gizmoBuf)
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
        0,0,0, 1,0.2,0.2,  1.6,0,0, 1,0.2,0.2,
        0,0,0, 0.2,0.95,0.35,  0,1.6,0, 0.2,0.95,0.35,
        0,0,0, 0.25,0.58,1,  0,0,1.6, 0.25,0.58,1,
      ]), gl.STATIC_DRAW)
    } catch {
      return null
    }

    canvas.addEventListener('webglcontextlost', e => {
      e.preventDefault()
      lost = true
    })
    canvas.addEventListener('webglcontextrestored', () => { lost = false })

    const cam = { yaw: 0.65, pitch: 0.42, distance: 12.0, target: [0, 0.8, 0] }
    let entities = []

    function getEye() {
      const cp = Math.cos(cam.pitch)
      return [
        cam.target[0] + cam.distance * cp * Math.sin(cam.yaw),
        cam.target[1] + cam.distance * Math.sin(cam.pitch),
        cam.target[2] + cam.distance * cp * Math.cos(cam.yaw),
      ]
    }

    function frameEntities(list) {
      if (!list || !list.length) {
        cam.target = [0, 0.8, 0]
        cam.distance = 12
        cam.yaw = 0.65
        cam.pitch = 0.42
        return
      }
      let lo = [Infinity, Infinity, Infinity]
      let hi = [-Infinity, -Infinity, -Infinity]
      for (const e of list) {
        const p = e.transform?.position || [0, 0, 0]
        const s = e.transform?.scale || [1, 1, 1]
        for (let k = 0; k < 3; k++) {
          lo[k] = Math.min(lo[k], p[k] - Math.abs(s[k]) * 0.5)
          hi[k] = Math.max(hi[k], p[k] + Math.abs(s[k]) * 0.5)
        }
      }
      cam.target = [(lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5, (lo[2] + hi[2]) * 0.5]
      const span = Math.max(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 2.5)
      cam.distance = Math.min(60, Math.max(5.5, span * 1.65))
    }

    function entityColor(i, name) {
      const lower = (name || '').toLowerCase()
      if (lower.includes('spawn') || lower.includes('player')) return [0.95, 0.55, 0.16]
      if (lower.includes('summit') || lower.includes('goal')) return [0.18, 0.88, 0.78]
      const hue = (i * 0.17 + 0.54) % 1.0
      const r = Math.min(1, Math.max(0, Math.abs(hue * 6 - 3) - 1))
      const g = Math.min(1, Math.max(0, 2 - Math.abs(hue * 6 - 2)))
      const b = Math.min(1, Math.max(0, 2 - Math.abs(hue * 6 - 4)))
      return [0.22 + r * 0.55, 0.24 + g * 0.55, 0.28 + b * 0.55]
    }

    function draw(optsIn) {
      if (lost) return false
      const w = canvas.clientWidth | 0
      const h = canvas.clientHeight | 0
      if (w < 2 || h < 2) return false
      const dpr = Math.min(window.devicePixelRatio || 1, optsIn.renderScale > 0.9 ? 2 : 1.25)
      const pw = Math.max(1, (w * dpr * (optsIn.renderScale || 1)) | 0)
      const ph = Math.max(1, (h * dpr * (optsIn.renderScale || 1)) | 0)
      if (canvas.width !== pw || canvas.height !== ph) {
        canvas.width = pw
        canvas.height = ph
      }
      entities = optsIn.entities || []
      const mood = ATMOSPHERES[optsIn.atmosphere] || ATMOSPHERES.golden_hour
      const sunDir = norm3(mood.sunDir)

      gl.viewport(0, 0, pw, ph)
      gl.enable(gl.DEPTH_TEST)
      gl.depthMask(true)
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT)

      const eye = getEye()
      const forward = norm3(sub3(cam.target, eye))
      const right = norm3(cross3(forward, [0, 1, 0]))
      const up = cross3(right, forward)
      const fov = 50 * Math.PI / 180
      const aspect = pw / ph
      const proj = perspective(fov, aspect, 0.1, 200)
      const view = lookAt(eye, cam.target, [0, 1, 0])
      const vp = mulMat4(proj, view)

      // 1. Atmospheric Sky Dome
      gl.disable(gl.DEPTH_TEST)
      gl.depthMask(false)
      gl.useProgram(skyProg)
      gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf)
      const aSky = gl.getAttribLocation(skyProg, 'aPos')
      gl.enableVertexAttribArray(aSky)
      gl.vertexAttribPointer(aSky, 2, gl.FLOAT, false, 0, 0)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uForward'), forward)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uRight'), right)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uUp'), up)
      gl.uniform1f(gl.getUniformLocation(skyProg, 'uTanHalfFov'), Math.tan(fov * 0.5))
      gl.uniform1f(gl.getUniformLocation(skyProg, 'uAspect'), aspect)
      gl.uniform1f(gl.getUniformLocation(skyProg, 'uTime'), performance.now() * 0.001)
      gl.uniform1f(gl.getUniformLocation(skyProg, 'uClouds'), optsIn.clouds !== false ? 1 : 0)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uSkyTop'), mood.skyTop)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uSkyBottom'), mood.skyBottom)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uSunDir'), sunDir)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uSunColor'), mood.sunColor)
      gl.uniform3fv(gl.getUniformLocation(skyProg, 'uAmbient'), mood.ambient)
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4)

      gl.enable(gl.DEPTH_TEST)
      gl.depthMask(true)

      // 2. Ground Grid with X/Z axes
      if (optsIn.grid !== false) {
        gl.enable(gl.BLEND)
        gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
        gl.useProgram(lineProg)
        gl.bindBuffer(gl.ARRAY_BUFFER, gridBuf)
        const aP = gl.getAttribLocation(lineProg, 'aPos')
        const aC = gl.getAttribLocation(lineProg, 'aCol')
        gl.enableVertexAttribArray(aP)
        gl.vertexAttribPointer(aP, 3, gl.FLOAT, false, 24, 0)
        gl.enableVertexAttribArray(aC)
        gl.vertexAttribPointer(aC, 3, gl.FLOAT, false, 24, 12)
        gl.uniformMatrix4fv(gl.getUniformLocation(lineProg, 'uVP'), false, vp)
        gl.uniform3fv(gl.getUniformLocation(lineProg, 'uEye'), eye)
        gl.uniform1f(gl.getUniformLocation(lineProg, 'uFade'), 1)
        gl.drawArrays(gl.LINES, 0, gridCount)
        gl.disable(gl.BLEND)
      }

      // 3. PBR Ground Plane (subtle glossy horizon stage)
      gl.useProgram(pbrProg)
      gl.bindBuffer(gl.ARRAY_BUFFER, cubeBuf)
      const pPos = gl.getAttribLocation(pbrProg, 'aPos')
      const pNrm = gl.getAttribLocation(pbrProg, 'aNormal')
      gl.enableVertexAttribArray(pPos)
      gl.vertexAttribPointer(pPos, 3, gl.FLOAT, false, 24, 0)
      gl.enableVertexAttribArray(pNrm)
      gl.vertexAttribPointer(pNrm, 3, gl.FLOAT, false, 24, 12)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uEye'), eye)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uSunDir'), sunDir)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uSunColor'), mood.sunColor)
      gl.uniform1f(gl.getUniformLocation(pbrProg, 'uSunIntensity'), mood.sunIntensity)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uAmbient'), mood.ambient)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uSkyTop'), mood.skyTop)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uSkyBottom'), mood.skyBottom)
      gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uFogColor'), mood.fog)
      gl.uniform1f(gl.getUniformLocation(pbrProg, 'uFogDensity'), mood.fogDensity)

      // 4. Entities (Lit or Wireframe)
      for (let i = 0; i < entities.length; i++) {
        const e = entities[i]
        const pos = e.transform?.position || [0, 0, 0]
        const scale = e.transform?.scale || [1, 1, 1]
        const m = modelMat(pos, scale)
        const mvp = mulMat4(vp, m)
        const base = entityColor(i, e.name)
        const isSel = i === optsIn.selected
        gl.uniformMatrix4fv(gl.getUniformLocation(pbrProg, 'uModel'), false, m)
        gl.uniformMatrix4fv(gl.getUniformLocation(pbrProg, 'uMVP'), false, mvp)
        gl.uniform3fv(gl.getUniformLocation(pbrProg, 'uAlbedo'), base)
        gl.uniform1f(gl.getUniformLocation(pbrProg, 'uRoughness'), i % 3 === 0 ? 0.22 : 0.42)
        gl.uniform1f(gl.getUniformLocation(pbrProg, 'uMetallic'), i % 2 === 0 ? 0.55 : 0.15)
        gl.uniform1f(gl.getUniformLocation(pbrProg, 'uEmissive'), /spawn|summit|goal/i.test(e.name || '') ? 0.45 : 0.0)
        gl.uniform1f(gl.getUniformLocation(pbrProg, 'uSelected'), isSel ? 1 : 0)
        gl.drawArrays(optsIn.wireframe ? gl.LINES : gl.TRIANGLES, 0, 36)
      }

      // 5. Selection XYZ Gizmo on top
      const sel = entities[optsIn.selected]
      if (sel) {
        const p = sel.transform?.position || [0, 0, 0]
        const gModel = modelMat(p, [1, 1, 1])
        const gVP = mulMat4(vp, gModel)
        gl.disable(gl.DEPTH_TEST)
        gl.useProgram(lineProg)
        gl.bindBuffer(gl.ARRAY_BUFFER, gizmoBuf)
        const aP = gl.getAttribLocation(lineProg, 'aPos')
        const aC = gl.getAttribLocation(lineProg, 'aCol')
        gl.enableVertexAttribArray(aP)
        gl.vertexAttribPointer(aP, 3, gl.FLOAT, false, 24, 0)
        gl.enableVertexAttribArray(aC)
        gl.vertexAttribPointer(aC, 3, gl.FLOAT, false, 24, 12)
        gl.uniformMatrix4fv(gl.getUniformLocation(lineProg, 'uVP'), false, gVP)
        gl.uniform3fv(gl.getUniformLocation(lineProg, 'uEye'), eye)
        gl.uniform1f(gl.getUniformLocation(lineProg, 'uFade'), 0)
        gl.drawArrays(gl.LINES, 0, 6)
        gl.enable(gl.DEPTH_TEST)
      }
      return true
    }

    function pick(clientX, clientY) {
      const rect = canvas.getBoundingClientRect()
      const nx = ((clientX - rect.left) / rect.width) * 2 - 1
      const ny = 1 - ((clientY - rect.top) / rect.height) * 2
      const eye = getEye()
      const forward = norm3(sub3(cam.target, eye))
      const right = norm3(cross3(forward, [0, 1, 0]))
      const up = cross3(right, forward)
      const fov = 50 * Math.PI / 180
      const aspect = rect.width / Math.max(1, rect.height)
      const th = Math.tan(fov * 0.5)
      const dir = norm3([
        forward[0] + right[0] * nx * th * aspect + up[0] * ny * th,
        forward[1] + right[1] * nx * th * aspect + up[1] * ny * th,
        forward[2] + right[2] * nx * th * aspect + up[2] * ny * th,
      ])
      let best = -1, bestT = Infinity
      for (let i = 0; i < entities.length; i++) {
        const p = entities[i].transform?.position || [0, 0, 0]
        const s = entities[i].transform?.scale || [1, 1, 1]
        let tmin = -Infinity, tmax = Infinity
        for (let a = 0; a < 3; a++) {
          const half = Math.abs(s[a]) * 0.5
          const inv = Math.abs(dir[a]) > 1e-6 ? 1 / dir[a] : 1e6
          let t1 = (p[a] - half - eye[a]) * inv
          let t2 = (p[a] + half - eye[a]) * inv
          if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp }
          tmin = Math.max(tmin, t1)
          tmax = Math.min(tmax, t2)
        }
        if (tmax >= Math.max(0, tmin) && tmin < bestT) {
          bestT = tmin
          best = i
        }
      }
      return best
    }

    return {
      backend,
      gpuName,
      orbit(dx, dy) {
        cam.yaw -= dx * 0.0075
        cam.pitch = Math.max(-1.45, Math.min(1.45, cam.pitch + dy * 0.0075))
      },
      pan(dx, dy) {
        const eye = getEye()
        const fwd = norm3(sub3(cam.target, eye))
        const right = norm3(cross3(fwd, [0, 1, 0]))
        const up = cross3(right, fwd)
        const s = cam.distance * 0.0014
        for (let k = 0; k < 3; k++) cam.target[k] += (-right[k] * dx + up[k] * dy) * s
      },
      zoom(delta) {
        cam.distance = Math.max(2.0, Math.min(90.0, cam.distance * Math.exp(delta * 0.14)))
      },
      fly(fwdStep, strafeStep) {
        const eye = getEye()
        const fwd = norm3(sub3(cam.target, eye))
        const right = norm3(cross3(fwd, [0, 1, 0]))
        for (let k = 0; k < 3; k++) cam.target[k] += (fwd[k] * fwdStep + right[k] * strafeStep) * 0.65
      },
      frame: frameEntities,
      draw,
      pick,
      info: () => `${backend} · ${gpuName}`,
    }
  }

  window.createNeonViewport = createNeonViewport
})()
