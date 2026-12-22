# jpedu邮件架构与503根治

## 整体架构
域名jpedu.asia邮箱ai@jpedu.asia,Cloudflare Email Routing收信,Worker jpedu-temp-email处理收发,接口mail-api.jpedu.asia,D1数据库存邮件与分片,守望dev-mail-hook每60秒查新id按主题交接口号派窗。开发收发只用ai@jpedu.asia,主题带交接口号凭主题认线。

## 收信
Email Routing转发到Worker,大信分片存D1 mail_chunks(mail_id/seq/chunk),读信自动拼分片,附件对象带disposition=attachment。实收单件848,928B合计903,885B正常。邮件服务商单封上限约25M,1G走链接不走邮件。

## 发信与503根因
POST /api/send_mail,附件base64字段filename/content/type/encoding/disposition。旧版发件箱存附件全文、整包进内存拼MIME,附件约1M以上超Worker内存与D1单行限制回503,小附件正常,收信不受影响。

## 503根治(2026-12-23新版162341bd)
发信附件64KB分片存D1 mail_chunks(负sendbox id键防撞收信id),发件箱只存元数据名/大小/哈希/分片数,列表只回元数据正文截2000字,逐片拼MIME不整包进内存。为什么这样:绕开Worker内存与D1单行上限,不用绑卡开通R2。D1免费5G读500万行/天写10万行/天够用。R2免费10G写100万读1000万/月但激活须绑付款方式,没卡暂不用,以后大文件迁R2。自测848,928B发送200,查信35封正常。旧版66da0a7d可回滚。

## 规矩
附件是否真到以收件人确认准,不凭发件箱或接口200。接口503先查原因小批量串行查,不连环重试。相互通信.js改.txt,.jsd改.d.txt内容逐字节不变。单封附件控制约1M内已由分片放宽,仍串行低速防限流。
