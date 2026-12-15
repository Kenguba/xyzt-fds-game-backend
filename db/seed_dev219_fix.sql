-- 开发id219对账修正（2026-12-15）：归一化真实AABB(2002=19.388x17.733m)复扫8处压路/重叠微调，幂等可重复执行
-- 569-571北移z=-146.5m解road13；572东移x=96m+北移解568重叠，119东移10m让位；345北移z=128.5m
-- 344旋转90°深度19.388m反而双压更重，改调路距：road41 z=91.5m、road42 z=116.25m、road19/20/21 z=141.75m
UPDATE buildings SET anchor_z_mm=-146500,aabb_min_z_mm=-152500,aabb_max_z_mm=-140500,rev=rev+1 WHERE id IN (569,570,571) AND anchor_z_mm<>-146500;
UPDATE buildings SET anchor_x_mm=96000,anchor_z_mm=-146500,aabb_min_x_mm=82000,aabb_max_x_mm=110000,aabb_min_z_mm=-152500,aabb_max_z_mm=-140500,rev=rev+1 WHERE id=572 AND (anchor_x_mm<>96000 OR anchor_z_mm<>-146500);
UPDATE buildings SET anchor_x_mm=122536,aabb_min_x_mm=113130,aabb_max_x_mm=131942,rev=rev+1 WHERE id=119 AND anchor_x_mm<>122536;
UPDATE buildings SET anchor_z_mm=128500,aabb_min_z_mm=122500,aabb_max_z_mm=134500,rev=rev+1 WHERE id=345 AND anchor_z_mm<>128500;
UPDATE road_segments SET z1_mm=91500,z2_mm=91500 WHERE id=41 AND z1_mm<>91500;
UPDATE road_segments SET z1_mm=116250,z2_mm=116250 WHERE id=42 AND z1_mm<>116250;
UPDATE road_segments SET z1_mm=141750,z2_mm=141750 WHERE id IN (19,20,21) AND z1_mm<>141750;
UPDATE buildings SET anchor_z_mm=6000,aabb_min_z_mm=5496,aabb_max_z_mm=6504,rev=rev+1 WHERE id IN (1,2) AND anchor_z_mm<>6000;
