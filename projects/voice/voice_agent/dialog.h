/*
 * dialog.h - 对话状态机与 pipeline 线程
 */
#ifndef VA_DIALOG_H
#define VA_DIALOG_H

struct va_agent;

int  va_dialog_start(struct va_agent *a);
void va_dialog_stop(struct va_agent *a);

#endif /* VA_DIALOG_H */
