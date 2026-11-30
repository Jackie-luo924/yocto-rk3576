替换kernel/drivers/net/can/rockchip/rk3576_canfd.c

修复canfd 对 can2.0设备兼容性问题：RK3506&RK3576初始化CAN为canfd，外接一个can2.0的设备，跑一段时间（大概2-3个小时）后，出现RK3506&RK3576 can接收异常，一直有id为000的数据。