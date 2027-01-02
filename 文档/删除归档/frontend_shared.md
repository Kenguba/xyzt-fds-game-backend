# 删除归档：frontend/shared/

> 源目录现路径：`frontend/shared/`
> 规则：本归档不参与运行、不计入生产代码量，原文逐字留存可按锚点恢复（id820 · 2027-01-02）。

## world-core.js

- **归档日期**：2027-01-02
- **批次与版本**：id820（`game1224` 路面按建筑 AABB 裁剪最小原位落码，基线 `main@d2b1f3d`）
- **状态**：已归档（废弃单栋人行道硬编码缺口安全删除）
- **原位置锚点**：`frontend/shared/world-core.js` 内 `buildCanonicalRoadNetwork` 地面道路分支 `if(r.kind !== 'quay')` 块中，紧接 `for(const sg of [-1, 1]){const sx=...` 之后、`else push('sidewalk',...)` 之前（原行 1434，含缩进与换行共 `208 B`，去首尾空白 `195 B`）
- **删除原因**：该段仅为单点 `x in [-83.2, -76.8], z in (-331, -325)` 硬编码人行道缺口，全仓零其他引用；已由通用 `exclusions` 2D 轴对齐矩形差集裁剪覆盖全部 694 栋建筑与地标四层路面（`asphalt`、`sidewalk`、`center_yellow`、`dash`），不再需要单栋硬编码特判。

### 原文全存

```js
            if(Math.abs(uz)<.05&&sz>-331&&sz<-325&&a<-83.2&&b>-76.8){for(const[p0,p1]of[[a,-83.2],[-76.8,b]])if(p1-p0>.2)push('sidewalk',0x8f9296,new THREE.BoxGeometry(p1-p0,.05,1.2),(p0+p1)/2,.11+yo,sz,0);}
```
