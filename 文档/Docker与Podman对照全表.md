# Docker 与 Podman 对照全表

> 一句话：Docker 是老一辈（2013 年），Podman 是新一辈（2018 年红帽推出）；两者跑的是同一种标准容器（OCI 镜像互通），命令几乎逐字一样，真正的区别只有一个——中间有没有一个 root 常驻的「总调度室」dockerd。

来源：海边的kafka《抽丝剥茧搞定中间件与架构系列｜云原生容器｜podman凭什么挑战docker，它的架构和生态是什么》（提取与总结见同目录评估文件；命令对照表为按视频「CLI 几乎一致」结论补齐的常用命令）

[抖音原视频](https://www.douyin.com/video/7720111504918179571)

## 一、新老定位

| | Docker（旧） | Podman（新） |
|---|---|---|
| 出生 | 2013 年 | 2018 年，红帽主导 |
| 地位 | 统治容器十多年，几乎是容器的代名词 | 红帽系服务器默认安装 |
| 组织方式 | 中央集权：一个 root 常驻进程 dockerd 管全部 | 去中心化：每条命令自己干活，无常驻进程 |
| 比喻 | 有 24 小时总调度室的物流公司 | 没有调度室，司机自己装卸、留个看守 |
| 护城河 / 卖点 | 开发体验成熟、生态完整、团队零上手成本 | 无单点、默认不用 root、与 K8s 同构 |

## 二、架构链路对照

| 环节 | Docker | Podman |
|---|---|---|
| 你敲的命令 | CLI 只是前台，本身不干活 | CLI 本人就是干活的 |
| 传令方式 | 经 docker.sock 把单子递给 dockerd | 无中间人，直接执行 |
| 调度 | dockerd（root 常驻）→ containerd | 无守护进程，fork/exec |
| 每容器看守 | shim | conmon（收输出、记退出码） |
| 真正建容器 | runc | crun / runc |
| 开机自启、崩溃重启 | dockerd 按 restart 策略管 | 交给 systemd 管（Quadlet 单元） |
| 网络配置 | dockerd 中央管 | Netavark（Podman 4+）；rootless 用用户态转发，Podman 5 默认 pasta |

## 三、常用命令对照（几乎逐字一样）

| 用途 | Docker | Podman | 相同？ |
|---|---|---|---|
| 启动容器 | `docker run -d --name web -p 8080:80 -v /data:/data nginx` | `podman run -d --name web -p 8080:80 -v /data:/data nginx` | ✅ 只换句首 |
| 看运行中 | `docker ps` | `podman ps` | ✅ |
| 看全部 | `docker ps -a` | `podman ps -a` | ✅ |
| 看日志 | `docker logs -f web` | `podman logs -f web` | ✅ |
| 启停重启删 | `docker stop/start/restart/rm web` | `podman stop/start/restart/rm web` | ✅ |
| 进容器 | `docker exec -it web sh` | `podman exec -it web sh` | ✅ |
| 拉镜像 | `docker pull nginx` | `podman pull nginx` | ✅ |
| 看镜像 | `docker images` | `podman images` | ✅ |
| 构建镜像 | `docker build -t 名字 .`（底层 BuildKit） | `podman build -t 名字 .`（底层可走 Buildah） | ✅ 命令同，引擎不同 |
| 网络 / 卷 | `docker network ls`、`docker volume ls` | `podman network ls`、`podman volume ls` | ✅ |
| 看详情 | `docker inspect web` | `podman inspect web` | ✅ |
| 多容器编排 | `docker compose up -d`（主场） | `podman compose up -d`（能用，非主场；正统是 Quadlet/systemd） | ⚠️ 写法同，托管方式不同 |
| 建 Pod | 无 | `podman pod create` | ❌ Podman 独有 |
| K8s YAML 互转 | 无 | `podman kube generate web > pod.yaml`、`podman kube play pod.yaml` | ❌ Podman 独有 |
| 多架构构建 | `docker buildx` | 无对应（靠 Buildah 分开做） | ❌ Docker 独有 |
| 切远程守护进程 | `docker context` | 无（没有守护进程可切） | ❌ Docker 独有 |
| 仓库间搬运检查镜像 | 集成在 docker 命令里 | 专职工具 Skopeo | ⚠️ 红帽拆分工具 |

参数同义：`-d` 后台、`--name` 命名、`-p` 端口映射、`-v` 卷挂载、`-e` 环境变量、`--restart` 重启策略，两边写法一致。rootless 小差别：普通用户绑不了 1024 以下端口，挂载有时要加 `:Z` / `:U` 处理权限标签。

## 四、特点对照

| 维度 | Docker | Podman |
|---|---|---|
| 守护进程 | 有，dockerd 以 root 常驻 | 无，命令退出只留 conmon |
| 单点风险 | dockerd 挂了/升级，全部容器受影响；live-restore 可保容器继续跑，但要手动开 | 没有守护进程可挂 |
| 权限 | 能碰 docker.sock ≈ 拿到主机 root；rootless 是后加的补丁 | 默认 rootless，用户命名空间把容器内 root 映射成宿主机普通用户 |
| 存储隔离 | 全部容器镜像集中在 /var/lib/docker | 各用户分开存：root 在系统目录，普通用户在自己家目录，互不可见 |
| 安全加固 | apparmor/seccomp 等 | 同左，红帽系另有 SELinux 自动给容器打标签，逃逸也碰不到宿主机其他文件 |
| 与 K8s 关系 | K8s 早已不用 Docker 做运行时 | 原生 Pod 概念，YAML 与集群互转，开发环境和集群近乎无缝 |
| 工具组织 | 一个 docker 包打天下（BuildKit、Desktop、Compose） | 拆给专职工具：Podman 运行、Buildah 构建、Skopeo 搬运，各管一摊 |
| 桌面体验 | Docker Desktop 最成熟（企业到规模要付费订阅） | Podman Desktop / Rancher Desktop 开源替代 |
| 兼容性 | OCI 镜像标准制定者之一 | 镜像与 Docker 双向互跑；能开 Docker API 兼容服务，旧工具照常连；可把 docker 别名成 podman |

## 五、同层其他选手（视频一并提到的）

- **nerdctl**：containerd 官方 CLI，命令几乎同 Docker，直驱 containerd 无调度室；机器已是 K8s 节点时排障用它
- **Apple container**：苹果 2025 年开源，Mac 上跑 Linux 容器，每容器一个轻量虚拟机，强隔离
- **LXC / Incus**：系统容器，装整套操作系统，像轻量虚拟机；要完整 OS 环境时用
- **桌面端**：Docker Desktop、Podman Desktop、Rancher Desktop（内置 K3s）、OrbStack（Mac 轻量）、Colima（开源）
- **运行时**：crun（C 写，启动快内存小）、youki（Rust，内存安全）；不可信负载用 gVisor（用户态内核拦截系统调用）、Kata Containers（每容器套轻量虚拟机）、Firecracker（AWS 微虚拟机），拿性能换隔离

## 六、选型六条（视频结论）

1. 个人开发 / 团队协作，尤其 Windows/macOS → Docker Desktop；避付费要开源 → Podman Desktop 或 Rancher Desktop；Mac 轻量 → OrbStack；强隔离 → 看 Apple container
2. Linux 服务器长跑业务，尤其红帽系、安全与最小权限要求高 → Podman
3. 已是 K8s 节点、底下 containerd、要直接排障 → nerdctl
4. 要完整操作系统环境、替代传统虚拟机 → LXC / Incus
5. 多租户、在线判题、跑用户上传代码等不可信负载 → 运行时换 gVisor / Kata / Firecracker
6. 对启动速度和内存极敏感的高密度部署 → 运行时用 crun

全部遵循 OCI 标准可自由组合，这是分层架构的好处。

## 七、本机结论（新加坡机，2026-12-17 实查）

- 现状：Ubuntu 24.04 + Docker 29.1.3，9 个容器运行中、8 个 Compose 项目；端口全绑 127.0.0.1、无特权容器、多数非 root 用户、docker 组为空只有 sudo 能碰 socket，安全姿势已很好
- 判断：现在换 Podman 不值——卖点收益已被现有做法抵掉大半，成本在 8 个项目改 Quadlet、部署脚本改命令、rootless UID 映射对账、Ubuntu 源 Podman 4.9 偏旧（无 pasta）
- 时机：换机或整机大重建时一次性切新版 Podman + Quadlet；现在先开 live-restore、清构建缓存与旧镜像（约 10GB）
- 详细盘点见同目录《新加坡机Docker用法与换Podman评估-20261217.md》

## 八、复查补漏（2026-12-17 二次核对视频 04:09–08:02）

- 选型编号规则确认为六条，没有第七条；画面选型图六行依次为：开发协作/桌面工具、服务器/Podman、K8s 节点/nerdctl、系统环境/LXC/Incus、多租户隔离/沙箱运行时、高密度部署
- 六条之外的分散选型点：Colima 只在桌面工具盘点里出现，没进选型第一条；youki（Rust，内存安全）是运行时选项，但没有对应编号规则；构建工具选 BuildKit 还是 Buildah 也没有编号规则，两者都产出 OCI 镜像
- Docker Desktop 企业到一定规模要付费订阅，选型要算进成本，这是第一条里开源替代的由来
- 沙箱运行时（gVisor/Kata/Firecracker）的取舍说清：拿一部分性能换比普通容器强得多的隔离
- 结尾分层组合图三行：引擎 Podman/Docker/nerdctl；构建 Buildah/BuildKit/OCI；运行时 runc/crun/youki——全部遵循 OCI 可自由组合
- 画面命令细节：流程图终端是 `docker run -d nginx`，nerdctl 页画面有 `nerdctl run nginx`
