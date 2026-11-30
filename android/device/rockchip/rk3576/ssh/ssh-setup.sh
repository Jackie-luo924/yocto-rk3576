#!/system/bin/sh
# RK3576 SSH (dropbear) 启动脚本
# 仅密钥登录（Android 无 /etc/shadow），root 用户，端口 22
D=/data/misc/dropbear
H=$D/home

mkdir -p $H/.ssh
chmod 0755 $D
chmod 0700 $H $H/.ssh
chown 0:0 $D $H $H/.ssh

# 首次启动：用镜像内置公钥初始化 authorized_keys（之后可用 adb 覆盖）
if [ ! -s $H/.ssh/authorized_keys ] && [ -s /vendor/etc/dropbear/authorized_keys ]; then
    cp /vendor/etc/dropbear/authorized_keys $H/.ssh/authorized_keys
fi
touch $H/.ssh/authorized_keys
chmod 0600 $H/.ssh/authorized_keys
chown 0:0 $H/.ssh/authorized_keys

# 主机密钥：dropbear -R 会尝试在 /etc/dropbear 下生成（只读分区，必然失败），
# 因此这里用 dropbearkey 显式生成到 /data/misc/dropbear（dropbearkey 与 dropbear
# 是同一个 multi-binary，靠 argv[0] 区分功能）
if [ ! -s $D/dropbear_ed25519_host_key ]; then
    /vendor/bin/dropbearkey -t ed25519 -f $D/dropbear_ed25519_host_key >/dev/null 2>&1
fi
if [ ! -s $D/dropbear_ecdsa_host_key ]; then
    /vendor/bin/dropbearkey -t ecdsa -s 256 -f $D/dropbear_ecdsa_host_key >/dev/null 2>&1
fi
if [ ! -s $D/dropbear_rsa_host_key ]; then
    /vendor/bin/dropbearkey -t rsa -s 2048 -f $D/dropbear_rsa_host_key >/dev/null 2>&1
fi

# 密码认证在编译期已关闭（Android 无 /etc/shadow），故不能使用 -s（该选项不存在）
exec /system/bin/logwrapper /vendor/bin/dropbear -F -E -p 22 \
    -r $D/dropbear_rsa_host_key \
    -r $D/dropbear_ecdsa_host_key \
    -r $D/dropbear_ed25519_host_key
