/*
 * 本文件不是 scrcpy 上游文件，由 RK3576 项目补充。
 * gradle 构建时会自动生成 BuildConfig，AOSP soong 构建需手工提供。
 */
package com.genymobile.scrcpy;

public final class BuildConfig {
    public static final boolean DEBUG = false;
    public static final String VERSION_NAME = "5.0.1";

    private BuildConfig() {
    }
}
