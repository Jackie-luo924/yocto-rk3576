#!/system/bin/sh
# RK3576 VNC 服务启动脚本
# 密码可由 persist 属性覆盖：setprop persist.rkvnc.password <新密码>
P=$(getprop persist.rkvnc.password)
if [ -z "$P" ]; then
    P=rk3576
fi
# -s 2: 1200x1920 缩放为 600x960；-f 4: 4 帧/秒
exec /vendor/bin/rkvnc -p 5900 -w "$P" -s 2 -f 4
