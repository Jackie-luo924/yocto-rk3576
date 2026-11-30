/*
 * control.h - 运维：健康文件、统计日志、退出控制
 */
#ifndef VA_CONTROL_H
#define VA_CONTROL_H

struct va_agent;

int  va_control_start(struct va_agent *a);
void va_control_stop(struct va_agent *a);

#endif /* VA_CONTROL_H */
