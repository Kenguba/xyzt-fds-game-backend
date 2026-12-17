-- Round 19 补充迁移：将 west_hill (id=1) 从西区住宅带 (-520m..-210m) 西移至城外西郊 (-700m..-540m, z -335m..+335m)
-- 目的：西区恢复平地住宅区，完整露出全部住宅建筑与道路，同时保留西郊丘陵地形分区（幂等可重复执行）
UPDATE terrain_zones
SET min_x_mm = -700000,
    max_x_mm = -540000,
    min_z_mm = -335000,
    max_z_mm =  335000,
    deleted_at = NULL
WHERE id = 1 AND map_id = 0;
