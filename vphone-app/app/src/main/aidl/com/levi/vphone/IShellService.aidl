package com.levi.vphone;

interface IShellService {
    void destroy() = 16777114;
    String exec(String cmd) = 1;
    void touch(int action, float x, float y, long downTime, int displayId) = 2;
    void key(int keyCode, int displayId) = 3;
}
