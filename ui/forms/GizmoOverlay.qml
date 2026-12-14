import QtQuick
import QtCanvas2D

Item {
  id: root

  required property var preview
  property Item backdropItem: null
  property string activeTool: "transform"
  property bool altHeld: false
  property bool snapHeld: false
  property var activeBlend: null
  property int activeBlendIndex: -1
  property bool isCameraTarget: false
  property string stage: "pre"
  property real orbitOriginX: 0.15
  property real orbitOriginY: 0.15
  property bool interacting: false

  readonly property bool isTransformTool: activeTool === "transform"
  readonly property bool isProbeTool: activeTool === "probe"
  readonly property bool axesLocked: !altHeld
  readonly property bool gridActive: isTransformTool
  readonly property bool overlayActive: isTransformTool || isProbeTool

  signal stageToggleRequested(string nextStage)
  signal undoSnapshotRequested(var snapshot)
  signal canvasPressed()

  readonly property var blendColors: ["#fde38a", "#5ce1e6", "#ff7b72", "#c084fc", "#6ee7b7"]

  property var cachedGrid: []
  property bool gridDirty: true
  property var cachedOrbit: []
  property bool orbitDirty: true

  property var activeTagRect: null
  property var partnerTagRect: null
  property var liveBadge: null

  property string dragKind: ""
  property var dragTransform: null
  property var dragStartMatrix: null
  property var dragStartDec: null
  property var dragStartWorld: null
  property real dragStartAngle: 0
  property real dragStartDist: 1
  property bool dragIsCamera: false

  function matIdentity() {
    return [1, 0, 0, 0, 1, 0];
  }

  function matFromSrs(tx, ty, sx, sy, deg, sh) {
    const r = (deg * Math.PI) / 180;
    const cs = Math.cos(r);
    const sn = Math.sin(r);
    const shearVal = sh || 0;
    return [cs * sx, (cs * shearVal - sn) * sy, tx, sn * sx, (sn * shearVal + cs) * sy, ty];
  }

  function matApply(m, x, y) {
    return [m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5]];
  }

  function matInvert(m) {
    const det = m[0] * m[4] - m[1] * m[3];
    if (Math.abs(det) < 1e-8) return matIdentity();
    const inv = 1 / det;
    const a = m[4] * inv;
    const b = -m[1] * inv;
    const c = -m[3] * inv;
    const d = m[0] * inv;
    return [a, b, -(a * m[2] + b * m[5]), c, d, -(c * m[2] + d * m[5])];
  }

  function matDecompose(m) {
    const a = m[0], b = m[1], tx = m[2], c = m[3], d = m[4], ty = m[5];
    const sx = Math.hypot(a, c);
    const rotRad = Math.atan2(c, a);
    const ux = sx > 1e-6 ? a / sx : 1;
    const uy = sx > 1e-6 ? c / sx : 0;
    const shearProj = b * ux + d * uy;
    const sy = -b * uy + d * ux;
    const shear = Math.abs(sy) > 1e-6 ? shearProj / sy : 0;
    return {
      tx: tx,
      ty: ty,
      sx: sx,
      sy: sy,
      rotDeg: (rotRad * 180) / Math.PI,
      shear: shear,
      det: a * d - b * c
    };
  }

  function isIdentityMat(m) {
    return Math.abs(m[0] - 1) < 1e-3 &&
        Math.abs(m[1]) < 1e-3 &&
        Math.abs(m[2]) < 1e-3 &&
        Math.abs(m[3]) < 1e-3 &&
        Math.abs(m[4] - 1) < 1e-3 &&
        Math.abs(m[5]) < 1e-3;
  }

  function readTransformMatrix(blend, stg) {
    if (!blend) return matIdentity();
    const t = stg === "post" ? blend.post : blend.pre;
    return t ? t.matrix : matIdentity();
  }

  function blendHasWarp(blend) {
    if (!blend) return false;
    if (blend.pre && !isIdentityMat(blend.pre.matrix)) return true;
    const formulas = blend.formulas;
    if (!formulas) return false;
    for (let i = 0; i < formulas.count; ++i) {
      const f = formulas.get(i);
      if (f && f.type !== "Linear" && Math.abs(f.weight) > 1e-4) return true;
    }
    return false;
  }

  function effectiveStageFor(blend, isCam) {
    if (!blend) return "post";
    if (isCam) {
      return (blend.pre && stage === "pre") ? "pre" : "post";
    }
    return blendHasWarp(blend) ? stage : "post";
  }

  function camToScreen(cx, cy) {
    const w = Math.max(1, projectModel.width);
    const h = Math.max(1, projectModel.height);
    const halfMax = 0.5 * Math.max(w, h);
    const lx = cx * halfMax + 0.5 * w;
    const ly = 0.5 * h - cy * halfMax;
    const p = preview.mapToItem(root, lx, ly);
    return [p.x, p.y];
  }

  function screenToCam(sx, sy) {
    const w = Math.max(1, projectModel.width);
    const h = Math.max(1, projectModel.height);
    const halfMax = 0.5 * Math.max(w, h);
    const p = root.mapToItem(preview, sx, sy);
    return [(p.x - 0.5 * w) / halfMax, (0.5 * h - p.y) / halfMax];
  }

  function worldToScreen(wx, wy, camMat) {
    const c = matApply(camMat, wx, wy);
    return camToScreen(c[0], c[1]);
  }

  function screenToWorld(sx, sy) {
    const camMat = overlayHelper.cameraMatrix();
    const c = screenToCam(sx, sy);
    return matApply(matInvert(camMat), c[0], c[1]);
  }

  function getGizmoGeometry(matrix, isCamera, camMat) {
    const mapPt = (lx, ly) => {
      const wp = matApply(matrix, lx, ly);
      return isCamera ? camToScreen(wp[0], wp[1]) : worldToScreen(wp[0], wp[1], camMat);
    };

    const O = mapPt(0, 0);
    const X = mapPt(1, 0);
    const Y = mapPt(0, 1);
    const MidXY = [(X[0] + Y[0]) * 0.5, (X[1] + Y[1]) * 0.5];

    // Compute rotation handle in world space so it is strictly invariant under
    // world-space rotation (no oscillation or wobble under anisotropic cameras).
    const ox = matrix[2], oy = matrix[5];
    const wxLen = Math.hypot(matrix[0], matrix[3]) || 1e-4;
    const wyLen = Math.hypot(matrix[1], matrix[4]) || 1e-4;
    let wmx = 0.5 * (matrix[0] + matrix[1]);
    let wmy = 0.5 * (matrix[3] + matrix[4]);
    let wMidDist = Math.hypot(wmx, wmy);
    let wdx, wdy;
    if (wMidDist < 1e-4) {
      wdx = -matrix[3] / wxLen;
      wdy = matrix[0] / wxLen;
      wMidDist = 0;
    } else {
      wdx = wmx / wMidDist;
      wdy = wmy / wMidDist;
    }
    const rotStemWorld = Math.max(0.15, Math.min(0.35, 0.25 * Math.max(wxLen, wyLen)));
    const worldRotRadius = wMidDist + rotStemWorld;
    const rotWorldX = ox + wdx * worldRotRadius;
    const rotWorldY = oy + wdy * worldRotRadius;
    const TriRotHandle = isCamera
        ? camToScreen(rotWorldX, rotWorldY)
        : worldToScreen(rotWorldX, rotWorldY, camMat);

    // Screen-space bisector (used only for placing the floating label outside the triangle).
    const vx = X[0] - O[0], vy = X[1] - O[1];
    const wx = Y[0] - O[0], wy = Y[1] - O[1];
    const lx = Math.hypot(vx, vy) || 1;
    const ly = Math.hypot(wx, wy) || 1;
    let bx = vx / lx + wx / ly;
    let by = vy / lx + wy / ly;
    const bLen = Math.hypot(bx, by);
    if (bLen < 1e-3) {
      bx = -vy / lx;
      by = vx / lx;
    } else {
      bx /= bLen;
      by /= bLen;
    }

    return {
      O: O, X: X, Y: Y, MidXY: MidXY, TriRotHandle: TriRotHandle,
      worldRotRadius: worldRotRadius,
      bisector: [bx, by]
    };
  }

  function placeTagBox(anchorX, anchorY, dirX, dirY, rw, rh) {
    let rx = anchorX - rw * 0.5;
    let ry = anchorY - rh * 0.5;
    if (dirX < -0.25) rx = anchorX - rw;
    else if (dirX > 0.25) rx = anchorX;
    if (dirY < -0.25) ry = anchorY - rh;
    else if (dirY > 0.25) ry = anchorY;

    rx = Math.max(8, Math.min(root.width - rw - 8, rx));
    ry = Math.max(46, Math.min(root.height - rh - 52, ry));
    return { x: rx, y: ry, w: rw, h: rh };
  }

  function rgbaFromHex(hex, a) {
    const clean = hex.charAt(0) === "#" ? hex.slice(1) : hex;
    const n = parseInt(clean, 16);
    const r = ((n >> 16) & 255) / 255;
    const g = ((n >> 8) & 255) / 255;
    const b = (n & 255) / 255;
    return Qt.rgba(r, g, b, a);
  }

  function addDashedLine(ctx, x0, y0, x1, y1, dashLen, gapLen) {
    const dx = x1 - x0;
    const dy = y1 - y0;
    const dist = Math.hypot(dx, dy);
    if (dist < 0.5) return;
    const ux = dx / dist;
    const uy = dy / dist;
    const step = dashLen + gapLen;
    for (let t = 0; t < dist; t += step) {
      const end = Math.min(dist, t + dashLen);
      ctx.moveTo(x0 + ux * t, y0 + uy * t);
      ctx.lineTo(x0 + ux * end, y0 + uy * end);
    }
  }

  function addDashedQuadCurve(ctx, x0, y0, cpx, cpy, x1, y1, segments) {
    const n = segments || 18;
    for (let i = 0; i < n; i += 2) {
      const t0 = i / n;
      const t1 = Math.min(1, (i + 1) / n);
      const mt0 = 1 - t0, mt1 = 1 - t1;
      const px0 = mt0 * mt0 * x0 + 2 * mt0 * t0 * cpx + t0 * t0 * x1;
      const py0 = mt0 * mt0 * y0 + 2 * mt0 * t0 * cpy + t0 * t0 * y1;
      const px1 = mt1 * mt1 * x0 + 2 * mt1 * t1 * cpx + t1 * t1 * x1;
      const py1 = mt1 * mt1 * y0 + 2 * mt1 * t1 * cpy + t1 * t1 * y1;
      ctx.moveTo(px0, py0);
      ctx.lineTo(px1, py1);
    }
  }

  function addDashedWorldCircle(ctx, wx, wy, worldRadius, isCamera, camMat, dashCount) {
    const n = dashCount || 40;
    const arcStep = (Math.PI * 2) / n;
    for (let i = 0; i < n; i += 2) {
      const a0 = i * arcStep;
      const a1 = (i + 1) * arcStep;
      const p0 = isCamera
          ? camToScreen(wx + Math.cos(a0) * worldRadius, wy + Math.sin(a0) * worldRadius)
          : worldToScreen(wx + Math.cos(a0) * worldRadius, wy + Math.sin(a0) * worldRadius, camMat);
      const p1 = isCamera
          ? camToScreen(wx + Math.cos(a1) * worldRadius, wy + Math.sin(a1) * worldRadius)
          : worldToScreen(wx + Math.cos(a1) * worldRadius, wy + Math.sin(a1) * worldRadius, camMat);
      ctx.moveTo(p0[0], p0[1]);
      ctx.lineTo(p1[0], p1[1]);
    }
  }

  function drawHandle(ctx, pt, colorHex, label, radius, active, diamond) {
    ctx.save();
    ctx.beginPath();
    if (diamond) {
      const r = active ? radius + 3 : radius + 1;
      ctx.moveTo(pt[0], pt[1] - r);
      ctx.lineTo(pt[0] + r, pt[1]);
      ctx.lineTo(pt[0], pt[1] + r);
      ctx.lineTo(pt[0] - r, pt[1]);
      ctx.closePath();
    } else {
      ctx.circle(pt[0], pt[1], active ? radius + 3 : radius);
    }
    ctx.fillStyle = active ? colorHex : Qt.rgba(0.07, 0.07, 0.09, 0.92);
    ctx.fill();
    ctx.lineWidth = 2.2;
    ctx.strokeStyle = colorHex;
    ctx.stroke();

    if (label) {
      ctx.font = "700 10px Inter";
      ctx.textAlign = "center";
      ctx.textBaseline = "middle";
      ctx.fillStyle = active ? "#121212" : colorHex;
      ctx.fillText(label, pt[0], pt[1] + 0.5);
    }
    ctx.restore();
  }

  function drawAxisRail(ctx, originPt, targetPt, colorHex) {
    const dx = targetPt[0] - originPt[0];
    const dy = targetPt[1] - originPt[1];
    const len = Math.hypot(dx, dy);
    if (len < 1) return;
    const ux = dx / len, uy = dy / len;
    ctx.save();
    ctx.beginPath();
    addDashedLine(ctx, originPt[0] - ux * 900, originPt[1] - uy * 900,
                  originPt[0] + ux * 900, originPt[1] + uy * 900, 5, 5);
    ctx.strokeStyle = rgbaFromHex(colorHex, 0.55);
    ctx.lineWidth = 1.5;
    ctx.stroke();
    ctx.restore();
  }

  function drawStageLinkArrow(ctx, fromPt, toPt) {
    const dx = toPt[0] - fromPt[0];
    const dy = toPt[1] - fromPt[1];
    const dist = Math.hypot(dx, dy);
    if (dist < 18) return;

    const midX = (fromPt[0] + toPt[0]) * 0.5 - (dy / dist) * Math.min(34, dist * 0.22);
    const midY = (fromPt[1] + toPt[1]) * 0.5 + (dx / dist) * Math.min(34, dist * 0.22);

    ctx.save();
    ctx.beginPath();
    addDashedQuadCurve(ctx, fromPt[0], fromPt[1], midX, midY, toPt[0], toPt[1], 16);
    ctx.strokeStyle = Qt.rgba(0.847, 0.706, 0.996, 0.6);
    ctx.lineWidth = 1.5;
    ctx.stroke();

    const tx = toPt[0] - midX;
    const ty = toPt[1] - midY;
    const tLen = Math.hypot(tx, ty) || 1;
    const ux = tx / tLen, uy = ty / tLen;
    const tipX = toPt[0] - ux * 13;
    const tipY = toPt[1] - uy * 13;
    ctx.beginPath();
    ctx.moveTo(tipX, tipY);
    ctx.lineTo(tipX - ux * 7 - uy * 4, tipY - uy * 7 + ux * 4);
    ctx.lineTo(tipX - ux * 7 + uy * 4, tipY - uy * 7 - ux * 4);
    ctx.closePath();
    ctx.fillStyle = Qt.rgba(0.847, 0.706, 0.996, 0.85);
    ctx.fill();
    ctx.restore();
  }

  function drawPartnerGhostGizmo(ctx, matrix, partnerStage, colorHex, camMat, activeGeo) {
    const g = getGizmoGeometry(matrix, false, camMat);
    const ghostColor = partnerStage === "post" ? "#d8b4fe" : colorHex;
    ctx.save();

    ctx.beginPath();
    ctx.moveTo(g.O[0], g.O[1]);
    ctx.lineTo(g.X[0], g.X[1]);
    ctx.lineTo(g.Y[0], g.Y[1]);
    ctx.closePath();
    ctx.fillStyle = rgbaFromHex(ghostColor, 0.05);
    ctx.fill();

    ctx.beginPath();
    addDashedLine(ctx, g.O[0], g.O[1], g.X[0], g.X[1], 5, 5);
    addDashedLine(ctx, g.X[0], g.X[1], g.Y[0], g.Y[1], 5, 5);
    addDashedLine(ctx, g.Y[0], g.Y[1], g.O[0], g.O[1], 5, 5);
    ctx.lineWidth = 1.4;
    ctx.strokeStyle = rgbaFromHex(ghostColor, 0.52);
    ctx.stroke();

    drawHandle(ctx, g.O, ghostColor, "", 7, false, partnerStage === "post");

    const label = partnerStage === "post" ? "◇ Stage" : "○ Warp";
    ctx.font = "600 10px Inter";
    const tw = ctx.measureText(label).width;
    const rw = tw + 10;
    const rh = 18;

    // Push ghost tag away from active gizmo origin so it never collides with O or active tag.
    let dx = activeGeo ? (g.O[0] - activeGeo.O[0]) : -g.bisector[0];
    let dy = activeGeo ? (g.O[1] - activeGeo.O[1]) : -g.bisector[1];
    const dLen = Math.hypot(dx, dy);
    if (dLen > 6) {
      dx /= dLen;
      dy /= dLen;
    } else if (activeGeo) {
      // Coincident origins: push perpendicular to active bisector
      dx = activeGeo.bisector[1];
      dy = -activeGeo.bisector[0];
    } else {
      dx = -0.707;
      dy = -0.707;
    }

    const box = placeTagBox(g.O[0] + dx * 18, g.O[1] + dy * 18, dx, dy, rw, rh);
    partnerTagRect = { x: box.x, y: box.y, w: box.w, h: box.h, stage: partnerStage };

    ctx.beginPath();
    ctx.roundRect(box.x, box.y, box.w, box.h, 5);
    ctx.fillStyle = Qt.rgba(0.07, 0.07, 0.09, 0.84);
    ctx.fill();
    ctx.strokeStyle = rgbaFromHex(ghostColor, 0.65);
    ctx.lineWidth = 1;
    ctx.stroke();

    ctx.fillStyle = ghostColor;
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    ctx.fillText(label, box.x + 5, box.y + box.h * 0.5);

    ctx.restore();
  }

  function drawSingleGizmo(ctx, matrix, colorHex, labelName, isSelected, isCamera, stageKind, hasPartner, camMat) {
    const g = getGizmoGeometry(matrix, isCamera, camMat);
    const isStage = !isCamera && stageKind === "post";
    const accent = isStage && hasPartner ? "#d8b4fe" : colorHex;
    ctx.save();

    if (!isSelected) ctx.globalAlpha = 0.34;

    if (isSelected && axesLocked) {
      if (dragKind === "xTip") drawAxisRail(ctx, g.O, g.X, "#ff7b72");
      if (dragKind === "yTip") drawAxisRail(ctx, g.O, g.Y, "#5ce1e6");
    }

    if (isSelected && dragKind === "triRotate") {
      ctx.beginPath();
      addDashedWorldCircle(ctx, matrix[2], matrix[5], g.worldRotRadius, isCamera, camMat, 48);
      ctx.strokeStyle = rgbaFromHex(accent, 0.45);
      ctx.lineWidth = 1.5;
      ctx.stroke();
    }

    ctx.beginPath();
    ctx.moveTo(g.O[0], g.O[1]);
    ctx.lineTo(g.X[0], g.X[1]);
    ctx.lineTo(g.Y[0], g.Y[1]);
    ctx.closePath();
    ctx.fillStyle = rgbaFromHex(accent, isSelected ? 0.14 : 0.06);
    ctx.fill();

    ctx.beginPath();
    if (isStage) {
      ctx.moveTo(g.O[0], g.O[1]);
      ctx.lineTo(g.X[0], g.X[1]);
      ctx.lineTo(g.Y[0], g.Y[1]);
      ctx.closePath();
    } else {
      addDashedLine(ctx, g.O[0], g.O[1], g.X[0], g.X[1], 4, 4);
      addDashedLine(ctx, g.X[0], g.X[1], g.Y[0], g.Y[1], 4, 4);
      addDashedLine(ctx, g.Y[0], g.Y[1], g.O[0], g.O[1], 4, 4);
    }
    ctx.lineWidth = isSelected ? (isStage ? 1.8 : 1.5) : 1;
    ctx.strokeStyle = rgbaFromHex(accent, isStage ? 0.8 : 0.55);
    ctx.stroke();

    if (isSelected && axesLocked) {
      const vx = g.X[0] - g.O[0], vy = g.X[1] - g.O[1];
      const wx = g.Y[0] - g.O[0], wy = g.Y[1] - g.O[1];
      const lx = Math.hypot(vx, vy), ly = Math.hypot(wx, wy);
      if (lx > 18 && ly > 18) {
        const sz = Math.min(13, lx * 0.25, ly * 0.25);
        const ux = (vx / lx) * sz, uy = (vy / lx) * sz;
        const vx2 = (wx / ly) * sz, vy2 = (wy / ly) * sz;
        ctx.beginPath();
        ctx.moveTo(g.O[0] + ux, g.O[1] + uy);
        ctx.lineTo(g.O[0] + ux + vx2, g.O[1] + uy + vy2);
        ctx.lineTo(g.O[0] + vx2, g.O[1] + vy2);
        ctx.strokeStyle = Qt.rgba(1, 1, 1, 0.35);
        ctx.lineWidth = 1.2;
        ctx.stroke();
      }
    }

    ctx.beginPath();
    ctx.moveTo(g.O[0], g.O[1]);
    ctx.lineTo(g.X[0], g.X[1]);
    ctx.lineWidth = isSelected ? 2.6 : 1.5;
    ctx.strokeStyle = isSelected ? "#ff7b72" : accent;
    ctx.stroke();

    ctx.beginPath();
    ctx.moveTo(g.O[0], g.O[1]);
    ctx.lineTo(g.Y[0], g.Y[1]);
    ctx.lineWidth = isSelected ? 2.6 : 1.5;
    ctx.strokeStyle = isSelected ? "#5ce1e6" : accent;
    ctx.stroke();

    if (isSelected) {
      ctx.beginPath();
      ctx.moveTo(g.MidXY[0], g.MidXY[1]);
      ctx.lineTo(g.TriRotHandle[0], g.TriRotHandle[1]);
      ctx.strokeStyle = rgbaFromHex(accent, 0.45);
      ctx.lineWidth = 1.4;
      ctx.stroke();

      drawHandle(ctx, g.O, accent, isStage ? "◇" : "O", 10, dragKind === "move", isStage);
      drawHandle(ctx, g.X, "#ff7b72", axesLocked ? "↔" : "X", 11, dragKind === "xTip", false);
      drawHandle(ctx, g.Y, "#5ce1e6", axesLocked ? "↕" : "Y", 11, dragKind === "yTip", false);
      drawHandle(ctx, g.MidXY, accent, "⤢", 9, dragKind === "uniformScale", false);
      drawHandle(ctx, g.TriRotHandle, "#fde38a", "↻", 10, dragKind === "triRotate", false);
    } else {
      drawHandle(ctx, g.O, accent, "", 5, false, isStage);
    }

    if (isSelected) {
      ctx.font = "600 11px Inter";
      const stageLabel = isStage ? "Stage" : "Warp";
      const label = isCamera
          ? qsTr("Camera")
          : hasPartner
            ? `${labelName} · ${stageLabel} ⇄`
            : `${labelName} · Stage`;
      const tw = ctx.measureText(label).width;
      const rw = tw + 12;
      const rh = 20;

      // Place active tag strictly outside the triangle (opposite the X+Y bisector)
      // so it never covers MidXY, X/Y tips, O, or the rotation handle.
      const outX = -g.bisector[0];
      const outY = -g.bisector[1];
      const box = placeTagBox(g.O[0] + outX * 22, g.O[1] + outY * 22, outX, outY, rw, rh);
      activeTagRect = hasPartner ? { x: box.x, y: box.y, w: box.w, h: box.h } : null;

      ctx.beginPath();
      ctx.roundRect(box.x, box.y, box.w, box.h, 6);
      ctx.fillStyle = Qt.rgba(0.07, 0.07, 0.09, 0.9);
      ctx.fill();
      ctx.strokeStyle = rgbaFromHex(accent, 0.72);
      ctx.lineWidth = 1.1;
      ctx.stroke();

      ctx.fillStyle = accent;
      ctx.textAlign = "left";
      ctx.textBaseline = "middle";
      ctx.fillText(label, box.x + 6, box.y + box.h * 0.5);
    }

    ctx.restore();
  }

  function drawWarpedGrid(ctx) {
    if (!gridActive || isCameraTarget || activeBlendIndex < 0 || !activeBlend) return;

    const N = 12;
    const range = 1.35;
    if (gridDirty) {
      cachedGrid = overlayHelper.computeWarpedGrid(activeBlendIndex, N, range);
      gridDirty = false;
    }
    if (!cachedGrid || cachedGrid.length < (N + 1) * (N + 1) * 3) return;

    const pts = [];
    let idx = 0;
    for (let iy = 0; iy <= N; ++iy) {
      const row = [];
      for (let ix = 0; ix <= N; ++ix) {
        const cx = cachedGrid[idx++];
        const cy = cachedGrid[idx++];
        const valid = cachedGrid[idx++] > 0;
        const sp = valid ? camToScreen(cx, cy) : [0, 0];
        row.push([sp[0], sp[1], valid]);
      }
      pts.push(row);
    }

    const viewportSpan = Math.min(
        preview.width * preview.scale * preview.zoom,
        preview.height * preview.scale * preview.zoom);
    const maxSeg = Math.max(260, viewportSpan * 0.85);
    const mid = Math.floor(N / 2);

    const gridColor = Qt.rgba(1.0, 1.0, 1.0, 0.65);
    const axisColor = Qt.rgba(1.0, 1.0, 1.0, 1.0);

    const gridSegs = [];
    const axisSegs = [];

    for (let iy = 0; iy <= N; ++iy) {
      const isAxis = iy === mid;
      for (let ix = 0; ix < N; ++ix) {
        const p = pts[iy][ix];
        const q = pts[iy][ix + 1];
        if (!p[2] || !q[2]) continue;
        if (Math.hypot(q[0] - p[0], q[1] - p[1]) > maxSeg) continue;
        if (isAxis) axisSegs.push(p, q);
        else gridSegs.push(p, q);
      }
    }

    for (let iy = 0; iy < N; ++iy) {
      for (let ix = 0; ix <= N; ++ix) {
        const isAxis = ix === mid;
        const p = pts[iy][ix];
        const q = pts[iy + 1][ix];
        if (!p[2] || !q[2]) continue;
        if (Math.hypot(q[0] - p[0], q[1] - p[1]) > maxSeg) continue;
        if (isAxis) axisSegs.push(p, q);
        else gridSegs.push(p, q);
      }
    }

    ctx.save();
    ctx.antialias = 1.0;

    if (gridSegs.length > 0) {
      ctx.beginPath();
      for (let i = 0; i < gridSegs.length; i += 2) {
        ctx.moveTo(gridSegs[i][0], gridSegs[i][1]);
        ctx.lineTo(gridSegs[i + 1][0], gridSegs[i + 1][1]);
      }
      ctx.lineWidth = 1.0;
      ctx.strokeStyle = gridColor;
      ctx.stroke();
    }

    if (axisSegs.length > 0) {
      ctx.beginPath();
      for (let i = 0; i < axisSegs.length; i += 2) {
        ctx.moveTo(axisSegs[i][0], axisSegs[i][1]);
        ctx.lineTo(axisSegs[i + 1][0], axisSegs[i + 1][1]);
      }
      ctx.lineWidth = interacting ? 1.4 : 1.15;
      ctx.strokeStyle = axisColor;
      ctx.stroke();
    }
    ctx.restore();
  }

  function ensureOrbitCached() {
    if (orbitDirty) {
      cachedOrbit = overlayHelper.computeOrbit(orbitOriginX, orbitOriginY, 26);
      orbitDirty = false;
    }
    return cachedOrbit && cachedOrbit.length >= 3;
  }

  function drawOrbitProbeLines(ctx) {
    if (!isProbeTool || !ensureOrbitCached()) return;

    ctx.save();
    let prev = camToScreen(cachedOrbit[0], cachedOrbit[1]);

    ctx.beginPath();
    ctx.circle(prev[0], prev[1], 12);
    ctx.fillStyle = Qt.rgba(1, 1, 1, 0.22);
    ctx.fill();
    ctx.lineWidth = 2;
    ctx.strokeStyle = "#ffffff";
    ctx.stroke();

    const steps = (cachedOrbit.length / 3) - 1;
    ctx.strokeStyle = "#ffffff";
    ctx.lineWidth = 1.8;
    for (let i = 1; i <= steps; ++i) {
      const cx = cachedOrbit[i * 3];
      const cy = cachedOrbit[i * 3 + 1];
      const next = camToScreen(cx, cy);
      const fade = 1 - (i - 1) / 28;

      ctx.globalAlpha = 0.55 + fade * 0.45;
      ctx.beginPath();
      ctx.moveTo(prev[0], prev[1]);
      ctx.lineTo(next[0], next[1]);
      ctx.stroke();

      prev = next;
    }
    ctx.restore();
  }

  function drawOrbitProbeDots(ctx) {
    if (!isProbeTool || !ensureOrbitCached()) return;

    ctx.save();
    const steps = (cachedOrbit.length / 3) - 1;
    for (let i = 1; i <= steps; ++i) {
      const cx = cachedOrbit[i * 3];
      const cy = cachedOrbit[i * 3 + 1];
      const bIdx = cachedOrbit[i * 3 + 2];
      const next = camToScreen(cx, cy);
      const col = blendColors[Math.max(0, bIdx) % blendColors.length];
      const fade = 1 - (i - 1) / 28;
      const r = (i - 1) > 18 ? 4.8 : 3.6;

      ctx.globalAlpha = 0.72 + fade * 0.28;
      ctx.beginPath();
      ctx.circle(next[0], next[1], r);
      ctx.fillStyle = col;
      ctx.fill();
      ctx.lineWidth = 1.5;
      ctx.strokeStyle = Qt.rgba(0.05, 0.05, 0.07, 0.9);
      ctx.stroke();
    }
    ctx.restore();
  }

  function drawLiveBadge(ctx) {
    if (!liveBadge) return;
    ctx.save();
    ctx.font = "600 12px monospace";
    const tw = ctx.measureText(liveBadge.text).width;
    const bx = Math.max(12, Math.min(root.width - tw - 24, liveBadge.pt[0] - tw * 0.5));
    const by = Math.max(54, liveBadge.pt[1] - 34);
    ctx.beginPath();
    ctx.roundRect(bx - 7, by - 11, tw + 14, 22, 6);
    ctx.fillStyle = Qt.rgba(0.07, 0.07, 0.09, 0.92);
    ctx.fill();
    ctx.strokeStyle = "#fde38a";
    ctx.lineWidth = 1.2;
    ctx.stroke();

    ctx.fillStyle = "#fde38a";
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    ctx.fillText(liveBadge.text, bx, by);
    ctx.restore();
  }

  function distPt(a, b) {
    return Math.hypot(a[0] - b[0], a[1] - b[1]);
  }

  function pointInTriangle(p, a, b, c) {
    const sign = (p1, p2, p3) =>
        (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1]);
    const d1 = sign(p, a, b);
    const d2 = sign(p, b, c);
    const d3 = sign(p, c, a);
    return !(((d1 < 0) || (d2 < 0) || (d3 < 0)) && ((d1 > 0) || (d2 > 0) || (d3 > 0)));
  }

  function pointInQuad(p, a, b, c, d) {
    return pointInTriangle(p, a, b, c) || pointInTriangle(p, a, c, d);
  }

  function hitRect(r, pt, pad) {
    return r &&
        pt[0] >= r.x - pad && pt[0] <= r.x + r.w + pad &&
        pt[1] >= r.y - pad && pt[1] <= r.y + r.h + pad;
  }

  function hitTestActiveGizmo(pt, g) {
    const hitRadius = 16;
    if (distPt(pt, g.TriRotHandle) <= hitRadius) return "triRotate";
    if (distPt(pt, g.X) <= hitRadius) return "xTip";
    if (distPt(pt, g.Y) <= hitRadius) return "yTip";
    if (distPt(pt, g.MidXY) <= hitRadius) return "uniformScale";
    if (distPt(pt, g.O) <= hitRadius || pointInTriangle(pt, g.O, g.X, g.Y)) return "move";
    return "";
  }

  function requestOverlayPaint() {
    gridCanvas.requestPaint();
    canvas.requestPaint();
  }

  onWidthChanged: requestOverlayPaint()
  onHeightChanged: requestOverlayPaint()
  onActiveToolChanged: {
    dragKind = "";
    dragTransform = null;
    liveBadge = null;
    interacting = false;
    gridDirty = true;
    orbitDirty = true;
    requestOverlayPaint();
  }
  onActiveBlendChanged: { gridDirty = true; requestOverlayPaint(); }
  onActiveBlendIndexChanged: { gridDirty = true; requestOverlayPaint(); }
  onIsCameraTargetChanged: { gridDirty = true; requestOverlayPaint(); }
  onStageChanged: requestOverlayPaint()
  onAltHeldChanged: requestOverlayPaint()
  Component.onCompleted: requestOverlayPaint()

  Connections {
    target: root.preview
    function onZoomChanged() { root.requestOverlayPaint(); }
    function onTranslationXChanged() { root.requestOverlayPaint(); }
    function onTranslationYChanged() { root.requestOverlayPaint(); }
    function onWidthChanged() { root.requestOverlayPaint(); }
    function onHeightChanged() { root.requestOverlayPaint(); }
  }

  Connections {
    target: projectModel
    function onProjectChanged() {
      root.gridDirty = true;
      root.orbitDirty = true;
      root.requestOverlayPaint();
    }
    function onWidthChanged() { root.requestOverlayPaint(); }
    function onHeightChanged() { root.requestOverlayPaint(); }
  }

  Connections {
    target: projectModel.system
    function onVisuallyChanged() {
      root.gridDirty = true;
      root.orbitDirty = true;
      root.requestOverlayPaint();
    }
  }

  Canvas2D {
    id: gridCanvas
    anchors.fill: parent
    fillColor: "transparent"
    alphaBlending: true
    visible: root.overlayActive

    onPaint: {
      const ctx = getContext("2d");
      if (!ctx || !root.overlayActive) return;
      if (root.isTransformTool) {
        root.drawWarpedGrid(ctx);
      } else if (root.isProbeTool) {
        root.drawOrbitProbeLines(ctx);
      }
    }
  }

  ShaderEffectSource {
    id: backdropSource
    sourceItem: root.backdropItem
    sourceRect: Qt.rect(0, 0, root.width, root.height)
    live: root.overlayActive
    hideSource: false
    smooth: false
  }

  ShaderEffectSource {
    id: gridSource
    sourceItem: gridCanvas
    live: root.overlayActive
    hideSource: true
    smooth: false
  }

  ShaderEffect {
    id: gridExclusionEffect
    anchors.fill: parent
    visible: root.overlayActive && root.backdropItem !== null
    property variant bg: backdropSource
    property variant grid: gridSource
    property real gridStrength: root.isProbeTool ? 0.92 : (root.interacting ? 0.80 : 0.48)
    fragmentShader: "qrc:/shaders/grid_exclusion.frag.qsb"
  }

  Canvas2D {
    id: canvas
    anchors.fill: parent
    fillColor: "transparent"
    alphaBlending: true
    visible: root.overlayActive

    onPaint: {
      const ctx = getContext("2d");
      if (!ctx || !root.overlayActive) return;

      if (root.isProbeTool) {
        root.drawOrbitProbeDots(ctx);
        return;
      }

      root.activeTagRect = null;
      root.partnerTagRect = null;

      const camMat = overlayHelper.cameraMatrix();
      const originScreen = root.worldToScreen(0, 0, camMat);
      ctx.save();
      ctx.beginPath();
      ctx.moveTo(originScreen[0] - 10, originScreen[1]);
      ctx.lineTo(originScreen[0] + 10, originScreen[1]);
      ctx.moveTo(originScreen[0], originScreen[1] - 10);
      ctx.lineTo(originScreen[0], originScreen[1] + 10);
      ctx.strokeStyle = Qt.rgba(1, 1, 1, 0.12);
      ctx.lineWidth = 1;
      ctx.stroke();
      ctx.restore();

      if (root.activeBlend) {
        if (root.isCameraTarget) {
          const effCamStage = root.effectiveStageFor(root.activeBlend, true);
          const mCam = root.readTransformMatrix(root.activeBlend, effCamStage);
          root.drawSingleGizmo(ctx, mCam, "#fde38a", qsTr("Camera"), true, true, effCamStage, false, camMat);
        } else {
          const hasWarp = root.blendHasWarp(root.activeBlend);
          const effStage = root.effectiveStageFor(root.activeBlend, false);
          const colorHex = root.blendColors[Math.max(0, root.activeBlendIndex) % root.blendColors.length];
          const bName = root.activeBlend.name
              ? root.activeBlend.name
              : qsTr("Blend %1").arg(root.activeBlendIndex + 1);

          const activeMat = root.readTransformMatrix(root.activeBlend, effStage);
          if (hasWarp) {
            const partnerStage = effStage === "post" ? "pre" : "post";
            const preMat = root.readTransformMatrix(root.activeBlend, "pre");
            const postMat = root.readTransformMatrix(root.activeBlend, "post");
            const partnerMat = partnerStage === "post" ? postMat : preMat;
            const preGeo = root.getGizmoGeometry(preMat, false, camMat);
            const postGeo = root.getGizmoGeometry(postMat, false, camMat);
            const activeGeo = effStage === "post" ? postGeo : preGeo;
            root.drawStageLinkArrow(ctx, preGeo.O, postGeo.O);
            root.drawPartnerGhostGizmo(ctx, partnerMat, partnerStage, colorHex, camMat, activeGeo);
          }

          root.drawSingleGizmo(ctx, activeMat, colorHex, bName, true, false, effStage, hasWarp, camMat);
        }
      }

      root.drawLiveBadge(ctx);
    }
  }

  MouseArea {
    id: pointerLayer
    anchors.fill: parent
    acceptedButtons: Qt.LeftButton
    hoverEnabled: true
    enabled: root.overlayActive

    onPressed: (mouse) => {
      root.canvasPressed();
      const pt = [mouse.x, mouse.y];

      if (root.isProbeTool) {
        const w = root.screenToWorld(pt[0], pt[1]);
        root.orbitOriginX = w[0];
        root.orbitOriginY = w[1];
        root.orbitDirty = true;
        root.dragKind = "orbitProbe";
        cursorShape = Qt.ClosedHandCursor;
        root.requestOverlayPaint();
        mouse.accepted = true;
        return;
      }

      if (root.hitRect(root.activeTagRect, pt, 4)) {
        root.stageToggleRequested(root.stage === "post" ? "pre" : "post");
        mouse.accepted = true;
        return;
      }

      if (root.hitRect(root.partnerTagRect, pt, 4)) {
        root.stageToggleRequested(root.partnerTagRect.stage);
        mouse.accepted = true;
        return;
      }

      const camMat = overlayHelper.cameraMatrix();

      if (root.activeBlend) {
        const effStage = root.effectiveStageFor(root.activeBlend, root.isCameraTarget);
        const mat = root.readTransformMatrix(root.activeBlend, effStage);
        const g = root.getGizmoGeometry(mat, root.isCameraTarget, camMat);
        const hitKind = root.hitTestActiveGizmo(pt, g);

        if (hitKind !== "") {
          const existed = effStage === "post" ? !!root.activeBlend.post : !!root.activeBlend.pre;
          root.undoSnapshotRequested({
            blend: root.activeBlend,
            stage: effStage,
            existed: existed,
            matrix: mat.slice()
          });

          if (effStage === "post" && !root.activeBlend.post) {
            root.activeBlend.addPost();
          } else if (effStage === "pre" && !root.activeBlend.pre) {
            root.activeBlend.addPre();
          }

          root.dragTransform = effStage === "post" ? root.activeBlend.post : root.activeBlend.pre;
          root.dragIsCamera = root.isCameraTarget;
          root.dragStartMatrix = mat.slice();
          root.dragStartDec = root.matDecompose(mat);
          root.dragStartWorld = root.isCameraTarget
              ? root.screenToCam(pt[0], pt[1])
              : root.screenToWorld(pt[0], pt[1]);
          const ox = mat[2], oy = mat[5];
          root.dragStartAngle = Math.atan2(root.dragStartWorld[1] - oy, root.dragStartWorld[0] - ox);
          root.dragStartDist = Math.max(0.05, Math.hypot(root.dragStartWorld[0] - ox, root.dragStartWorld[1] - oy));
          root.dragKind = hitKind;
          root.interacting = true;
          cursorShape = Qt.ClosedHandCursor;
          root.requestOverlayPaint();
          mouse.accepted = true;
          return;
        }

        if (!root.isCameraTarget && root.blendHasWarp(root.activeBlend)) {
          const partnerStage = effStage === "post" ? "pre" : "post";
          const partnerMat = root.readTransformMatrix(root.activeBlend, partnerStage);
          const pg = root.getGizmoGeometry(partnerMat, false, camMat);
          const hitGhost = root.distPt(pt, pg.O) <= 20 ||
              root.pointInTriangle(pt, pg.O, pg.X, pg.Y);
          if (hitGhost) {
            root.stageToggleRequested(partnerStage);
            mouse.accepted = true;
            return;
          }
        }
      }

      mouse.accepted = false;
    }

    onPositionChanged: (mouse) => {
      const pt = [mouse.x, mouse.y];

      if (root.dragKind === "orbitProbe") {
        const w = root.screenToWorld(pt[0], pt[1]);
        root.orbitOriginX = w[0];
        root.orbitOriginY = w[1];
        root.orbitDirty = true;
        root.requestOverlayPaint();
        return;
      }

      if (root.dragKind !== "" && root.dragTransform) {
        const curWorld = root.dragIsCamera
            ? root.screenToCam(pt[0], pt[1])
            : root.screenToWorld(pt[0], pt[1]);
        const sm = root.dragStartMatrix;
        const ox = sm[2], oy = sm[5];
        const altHeldNow = root.altHeld || ((mouse.modifiers & Qt.AltModifier) !== 0);
        const snapNow = root.snapHeld || ((mouse.modifiers & Qt.ControlModifier) !== 0);
        const snapUnit = (v) => Math.round(v * 10) / 10;

        if (root.dragKind === "move") {
          let ntx = ox + (curWorld[0] - root.dragStartWorld[0]);
          let nty = oy + (curWorld[1] - root.dragStartWorld[1]);
          if (snapNow) {
            ntx = snapUnit(ntx);
            nty = snapUnit(nty);
          }
          root.dragTransform.setMatrix(sm[0], sm[1], ntx, sm[3], sm[4], nty);
          root.liveBadge = { text: `Move (${ntx.toFixed(2)}, ${nty.toFixed(2)})`, pt: pt };
        } else if (root.dragKind === "xTip") {
          let vx = curWorld[0] - ox;
          let vy = curWorld[1] - oy;
          if (!altHeldNow) {
            const len0 = Math.hypot(sm[0], sm[3]) || 1;
            const ux = sm[0] / len0, uy = sm[3] / len0;
            let proj = vx * ux + vy * uy;
            if (snapNow) proj = snapUnit(proj);
            if (Math.abs(proj) < 0.05) proj = proj < 0 ? -0.1 : 0.1;
            proj = Math.max(-3.5, Math.min(3.5, proj));
            root.dragTransform.setMatrix(ux * proj, sm[1], ox, uy * proj, sm[4], oy);
            root.liveBadge = { text: `Scale X: ${proj.toFixed(2)}`, pt: pt };
          } else {
            if (snapNow) {
              vx = snapUnit(vx);
              vy = snapUnit(vy);
            }
            root.dragTransform.setMatrix(vx, sm[1], ox, vy, sm[4], oy);
            root.liveBadge = { text: `Free X (${vx.toFixed(2)}, ${vy.toFixed(2)})`, pt: pt };
          }
        } else if (root.dragKind === "yTip") {
          let vx = curWorld[0] - ox;
          let vy = curWorld[1] - oy;
          if (!altHeldNow) {
            const len0 = Math.hypot(sm[1], sm[4]) || 1;
            const ux = sm[1] / len0, uy = sm[4] / len0;
            let proj = vx * ux + vy * uy;
            if (snapNow) proj = snapUnit(proj);
            if (Math.abs(proj) < 0.05) proj = proj < 0 ? -0.1 : 0.1;
            proj = Math.max(-3.5, Math.min(3.5, proj));
            root.dragTransform.setMatrix(sm[0], ux * proj, ox, sm[3], uy * proj, oy);
            root.liveBadge = { text: `Scale Y: ${proj.toFixed(2)}`, pt: pt };
          } else {
            if (snapNow) {
              vx = snapUnit(vx);
              vy = snapUnit(vy);
            }
            root.dragTransform.setMatrix(sm[0], vx, ox, sm[3], vy, oy);
            root.liveBadge = { text: `Free Y (${vx.toFixed(2)}, ${vy.toFixed(2)})`, pt: pt };
          }
        } else if (root.dragKind === "uniformScale") {
          const curDist = Math.max(0.05, Math.hypot(curWorld[0] - ox, curWorld[1] - oy));
          let sf = Math.max(0.08, Math.min(4.0, curDist / root.dragStartDist));
          if (snapNow) {
            const startSx = Math.hypot(sm[0], sm[3]) || 1;
            const snappedSx = Math.max(0.1, snapUnit(startSx * sf));
            sf = snappedSx / startSx;
          }
          root.dragTransform.setMatrix(sm[0] * sf, sm[1] * sf, ox, sm[3] * sf, sm[4] * sf, oy);
          const curSx = Math.hypot(sm[0] * sf, sm[3] * sf);
          root.liveBadge = {
            text: snapNow ? `Scale ${curSx.toFixed(2)}` : `Scale ×${sf.toFixed(2)}`,
            pt: pt
          };
        } else if (root.dragKind === "triRotate") {
          const curAngle = Math.atan2(curWorld[1] - oy, curWorld[0] - ox);
          let dAng = curAngle - root.dragStartAngle;
          if (snapNow) {
            const stepDeg = 15;
            const startRotDeg = root.dragStartDec.rotDeg;
            const targetDeg = Math.round((startRotDeg + (dAng * 180) / Math.PI) / stepDeg) * stepDeg;
            dAng = ((targetDeg - startRotDeg) * Math.PI) / 180;
          }
          const cs = Math.cos(dAng), sn = Math.sin(dAng);
          root.dragTransform.setMatrix(
              cs * sm[0] - sn * sm[3],
              cs * sm[1] - sn * sm[4],
              ox,
              sn * sm[0] + cs * sm[3],
              sn * sm[1] + cs * sm[4],
              oy);
          const finalRot = Math.round(root.matDecompose(root.dragTransform.matrix).rotDeg);
          root.liveBadge = { text: `Rotate ${finalRot}°`, pt: pt };
        }

        root.gridDirty = true;
        root.orbitDirty = true;
        root.requestOverlayPaint();
        return;
      }

      if (root.isProbeTool) {
        cursorShape = Qt.CrossCursor;
        return;
      }

      if (root.hitRect(root.activeTagRect, pt, 4) || root.hitRect(root.partnerTagRect, pt, 4)) {
        cursorShape = Qt.PointingHandCursor;
        return;
      }
      if (root.activeBlend) {
        const camMat = overlayHelper.cameraMatrix();
        const effStage = root.effectiveStageFor(root.activeBlend, root.isCameraTarget);
        const mat = root.readTransformMatrix(root.activeBlend, effStage);
        const g = root.getGizmoGeometry(mat, root.isCameraTarget, camMat);
        const hit = root.hitTestActiveGizmo(pt, g);
        if (hit === "move") cursorShape = Qt.OpenHandCursor;
        else if (hit !== "") cursorShape = Qt.PointingHandCursor;
        else cursorShape = Qt.ArrowCursor;
      } else {
        cursorShape = Qt.ArrowCursor;
      }
    }

    onReleased: {
      root.dragKind = "";
      root.dragTransform = null;
      root.liveBadge = null;
      root.interacting = false;
      cursorShape = root.isProbeTool ? Qt.CrossCursor : Qt.ArrowCursor;
      root.requestOverlayPaint();
    }

    onCanceled: {
      root.dragKind = "";
      root.dragTransform = null;
      root.liveBadge = null;
      root.interacting = false;
      cursorShape = root.isProbeTool ? Qt.CrossCursor : Qt.ArrowCursor;
      root.requestOverlayPaint();
    }
  }
}
