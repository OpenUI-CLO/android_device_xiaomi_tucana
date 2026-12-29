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

/** Maps panel coordinates, which do not rotate, to the coordinates of the rotated display. */
final class FodGeometry {
    private FodGeometry() {}

    /**
     * @param rotation Surface.ROTATION_* (0 to 3, in steps of 90 degrees)
     * @param width panel width in its natural orientation
     */
    static int displayX(int rotation, int x, int y, int width, int height) {
        switch (rotation) {
            case 1:
                return y;
            case 2:
                return width - x;
            case 3:
                return height - y;
            default:
                return x;
        }
    }

    static int displayY(int rotation, int x, int y, int width, int height) {
        switch (rotation) {
            case 1:
                return width - x;
            case 2:
                return height - y;
            case 3:
                return x;
            default:
                return y;
        }
    }
}
