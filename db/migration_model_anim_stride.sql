-- R12: model_animation_mounts.stride (m/cycle)
ALTER TABLE model_animation_mounts ADD COLUMN IF NOT EXISTS stride REAL;
UPDATE model_animation_mounts m SET stride=v.s FROM (VALUES
('sky_flyer','walk',2.64),('sky_flyer','run',4.02),('sky_flyer','sprint',4.61),
('soldier','walk',1.19),('soldier','run',2.28),('soldier','sprint',3.05),
('ranger','walk',1.19),('ranger','run',2.28),('ranger','sprint',3.05),
('robert','walk',1.19),('robert','run',2.28),
('yuki','walk',1.16),('yuki','run',2.23),
('runner_woman','walk',1.18),('runner_woman','run',2.26),('runner_woman','sprint',3.01),
('pet_001','walk',1.10),('pet_001','run',2.20)
) AS v(mc,st,s) WHERE m.model_code=v.mc AND m.state=v.st;
