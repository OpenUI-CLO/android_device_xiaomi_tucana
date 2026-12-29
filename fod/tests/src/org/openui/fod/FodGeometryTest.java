/*
 * Copyright (C) 2026 The OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package org.openui.fod;

import static org.junit.Assert.assertEquals;

import org.junit.Test;

public class FodGeometryTest {
    private static final int W = 1080;
    private static final int H = 2340;

    private static void check(int rotation, int x, int y, int expectedX, int expectedY) {
        assertEquals(expectedX, FodGeometry.displayX(rotation, x, y, W, H));
        assertEquals(expectedY, FodGeometry.displayY(rotation, x, y, W, H));
    }

    @Test
    public void sensorInEveryRotation() {
        check(0, 540, 1810, 540, 1810);
        check(1, 540, 1810, 1810, 540);
        check(2, 540, 1810, 540, 530);
        check(3, 540, 1810, 530, 540);
    }

    @Test
    public void cornersInEveryRotation() {
        // Top left of the panel: bottom left, bottom right and top right of the rotated display.
        check(1, 0, 0, 0, W);
        check(2, 0, 0, W, H);
        check(3, 0, 0, H, 0);
        // Top right of the panel.
        check(1, W, 0, 0, 0);
        check(2, W, 0, 0, H);
        check(3, W, 0, H, W);
    }

    @Test
    public void fourQuarterTurnsGiveTheSamePoint() {
        int x = 123;
        int y = 456;
        int w = W;
        int h = H;
        for (int i = 0; i < 4; i++) {
            int nx = FodGeometry.displayX(1, x, y, w, h);
            int ny = FodGeometry.displayY(1, x, y, w, h);
            x = nx;
            y = ny;
            int t = w;
            w = h;
            h = t;
        }
        assertEquals(123, x);
        assertEquals(456, y);
    }
}
