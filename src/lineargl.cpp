/*
 *  Linear GL
 *
 *  Copyright (C) 2027 Harlan Murphy
 *  Orbis Software - orbisoftware@gmail.com
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

//
// Controls:
//   - Mouse wheel: zoom (or +/- keys if wheel not supported)
//   - Left drag or mouse-wheel click/drag: pan
//   - Right drag (third mouse button): rotation is disabled
//   - H: set horizontal orientation
//   - V: set vertical orientation
//   - Click a circle beside a node: expand/collapse its children
//   - E: expand the base node and every child node
//   - C: collapse the base node and every child node
//   - F: toggle fullscreen
//   - ESC: quit

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include <cmath>
#include <algorithm>

#include "tinyxml2.h"
#include <GL/glut.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------------------------- Config ----------------------------

static bool  LABEL_LEAVES_ONLY  = false;   // press 'L' to toggle

// Linear layout spacing
// LEVEL_GAP is the clear distance between the end of one capsule tier and
// the start of the next tier.  Capsule widths are added automatically.
static float LEVEL_GAP          = 25.0f;
static float SIBLING_GAP        = 40.0f;   // spacing between adjacent leaves

enum class LayoutOrientation { Horizontal, Vertical };
static LayoutOrientation g_layout = LayoutOrientation::Vertical; // H = horizontal, V = vertical

// Links
static bool  LINKS_CURVED       = true;    // curved links enabled
static int   BEZIER_SAMPLES     = 28;      // segments per edge curve (if LINKS_CURVED)

// Less curvy control: lower = straighter
static float BEZIER_BEND_FACTOR = 0.75f;

// Stroke text (rotatable)
static void* LABEL_STROKE_FONT  = GLUT_STROKE_ROMAN;
static float LABEL_STROKE_SCALE = 0.060f; // world scaling; tune for your data

// Capsule geometry around each label (world units)
static float CAPSULE_PAD_X      = 5.0f;
static float CAPSULE_PAD_Y      = 3.0f;
static float STROKE_FONT_HEIGHT = 119.0f; // nominal GLUT_STROKE_ROMAN height
static int   CAPSULE_ARC_SEGS   = 16;     // segments per rounded end

// Base view height in world units (used for ortho & pixel->world conversion)
static float BASE_HALF_H        = 400.0f;

struct Node {
    std::string id;
    std::string text;
    Node* parent = nullptr;
    std::vector<std::unique_ptr<Node>> children;
    bool expanded = false;  // Nodes begin collapsed; the circle toggles child visibility.

    int depth = 0;
    int leafCount = 0;

    float angle = 0.0f;
    float radius = 0.0f;
    float x = 0.0f, y = 0.0f;
};

static int g_autoId = 1;
static std::unique_ptr<Node> g_root;

static int   g_winW = 1000;
static int   g_winH = 900;

static float g_zoom = 1.0f;
static float g_panX = 0.0f, g_panY = 0.0f;

enum class DragMode { None, Pan };
static DragMode g_dragMode = DragMode::None;
static int   g_lastMouseX = 0, g_lastMouseY = 0;

static bool g_fullscreen = false;
static int  g_winX = 100, g_winY = 100;               // restore position
static int  g_winW_prev = 1000, g_winH_prev = 900;    // restore size

enum class TextAlign { Start, Center, End };

static float strokeTextWidth(void* font, const std::string& s) {
    float w = 0.0f;
    for (unsigned char c : s) w += float(glutStrokeWidth(font, c));
    return w;
}

static bool labelIsVisible(const Node* n) {
    return (n == g_root.get()) || !LABEL_LEAVES_ONLY || n->children.empty();
}

static float capsuleHeight() {
    return STROKE_FONT_HEIGHT * LABEL_STROKE_SCALE + 2.0f * CAPSULE_PAD_Y;
}

static float capsuleLength(const Node* n) {
    if (!labelIsVisible(n)) return 0.0f;
    float textLength = strokeTextWidth(LABEL_STROKE_FONT, n->text) * LABEL_STROKE_SCALE;
    return std::max(capsuleHeight(), textLength + 2.0f * CAPSULE_PAD_X);
}

static void hierarchyAxis(float& ux, float& uy) {
    if (g_layout == LayoutOrientation::Horizontal) {
        ux = 1.0f; uy = 0.0f;
    } else {
        ux = 0.0f; uy = -1.0f;
    }
}

// Draw a capsule whose start point is (x,y) and whose long axis follows the
// hierarchy direction.  Its endpoint is capsuleLength units farther along.
static void drawCapsule(float x, float y, float length, float height) {
    if (length <= 0.0f || height <= 0.0f) return;

    float angleDeg = (g_layout == LayoutOrientation::Horizontal) ? 0.0f : -90.0f;
    float r = 0.5f * height;
    float leftCenter = r;
    float rightCenter = std::max(r, length - r);

    glPushMatrix();
    glTranslatef(x, y, 0.0f);
    glRotatef(angleDeg, 0.0f, 0.0f, 1.0f);

    // RGB(66, 139, 202) fill keeps nearby geometry from showing through the label.
    glColor4f(66.0f / 255.0f, 139.0f / 255.0f, 202.0f / 255.0f, 1.0f);
    // A convex polygon uses only the perimeter vertices.  This avoids the
    // erroneous center-to-boundary triangle that a triangle fan can produce.
    glBegin(GL_POLYGON);
    for (int i = 0; i <= CAPSULE_ARC_SEGS; ++i) {
        float a = -0.5f * float(M_PI) + float(M_PI) * float(i) / float(CAPSULE_ARC_SEGS);
        glVertex2f(rightCenter + std::cos(a) * r, std::sin(a) * r);
    }
    for (int i = 0; i <= CAPSULE_ARC_SEGS; ++i) {
        float a = 0.5f * float(M_PI) + float(M_PI) * float(i) / float(CAPSULE_ARC_SEGS);
        glVertex2f(leftCenter + std::cos(a) * r, std::sin(a) * r);
    }
    glEnd();

    glColor4f(0.12f, 0.12f, 0.12f, 0.95f);
    glLineWidth(1.0f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i <= CAPSULE_ARC_SEGS; ++i) {
        float a = -0.5f * float(M_PI) + float(M_PI) * float(i) / float(CAPSULE_ARC_SEGS);
        glVertex2f(rightCenter + std::cos(a) * r, std::sin(a) * r);
    }
    for (int i = 0; i <= CAPSULE_ARC_SEGS; ++i) {
        float a = 0.5f * float(M_PI) + float(M_PI) * float(i) / float(CAPSULE_ARC_SEGS);
        glVertex2f(leftCenter + std::cos(a) * r, std::sin(a) * r);
    }
    glEnd();

    glPopMatrix();
}

static void drawStrokeStringRotatedAligned(float x, float y,
                                           float angleDeg,
                                           float scale,
                                           void* font,
                                           const std::string& s,
                                           TextAlign align)
{
    glPushMatrix();
    glTranslatef(x, y, 0.0f);
    glRotatef(angleDeg, 0.0f, 0.0f, 1.0f);
    glScalef(scale, scale, 1.0f);

    float w = strokeTextWidth(font, s);
    if (align == TextAlign::Center) glTranslatef(-0.5f * w, 0.0f, 0.0f);
    else if (align == TextAlign::End) glTranslatef(-w, 0.0f, 0.0f);

    for (unsigned char c : s) glutStrokeCharacter(font, c);
    glPopMatrix();
}

static std::string getAttr(tinyxml2::XMLElement* el, const char* name) {
    const char* v = el->Attribute(name);
    return v ? std::string(v) : std::string();
}

static std::unique_ptr<Node> parseNode(tinyxml2::XMLElement* xmlNode, Node* parent) {
    auto n = std::make_unique<Node>();
    n->parent = parent;

    n->text = getAttr(xmlNode, "TEXT");
    n->id   = getAttr(xmlNode, "ID");

    if (n->id.empty()) n->id = "auto_" + std::to_string(g_autoId++);
    if (n->text.empty()) n->text = n->id;

    for (tinyxml2::XMLElement* c = xmlNode->FirstChildElement("node"); c; c = c->NextSiblingElement("node")) {
        auto child = parseNode(c, n.get());
        n->children.insert(n->children.begin(), std::move(child));
    }
    return n;
}

// Set the expanded state of the base node and every descendant.
static void setExpandedRecursive(Node* n, bool expanded) {
    n->expanded = expanded;
    for (auto& ch : n->children) setExpandedRecursive(ch.get(), expanded);
}

static std::unique_ptr<Node> loadFreeMind(const char* path) {
    tinyxml2::XMLDocument doc;
    if (doc.LoadFile(path) != tinyxml2::XML_SUCCESS) {
        std::fprintf(stderr, "Failed to load %s\n", path);
        return nullptr;
    }

    auto* mapEl = doc.FirstChildElement("map");
    if (!mapEl) { std::fprintf(stderr, "No <map> element.\n"); return nullptr; }

    auto* rootEl = mapEl->FirstChildElement("node");
    if (!rootEl) { std::fprintf(stderr, "No root <node> element.\n"); return nullptr; }

    return parseNode(rootEl, nullptr);
}

// ---------------------------- Layout ----------------------------

static int computeDepthAndLeaves(Node* n, int depth) {
    n->depth = depth;
    if (n->children.empty()) { n->leafCount = 1; return 1; }

    int sum = 0;
    if (!n->expanded) { n->leafCount = 1; return 1; }
    for (auto& ch : n->children) sum += computeDepthAndLeaves(ch.get(), depth + 1);
    n->leafCount = std::max(1, sum);
    return n->leafCount;
}

static void assignLinearPositions(Node* n, float& cursor,
                                  LayoutOrientation orient,
                                  const std::vector<float>& levelOffsets) {
    if (n->children.empty()) {
        if (orient == LayoutOrientation::Horizontal) {
            n->x = levelOffsets[n->depth];
            n->y = cursor;
        } else {
            n->x = cursor;
            n->y = -levelOffsets[n->depth];
        }
        cursor += SIBLING_GAP;
        return;
    }

    float firstCoord = 0.0f;
    float lastCoord  = 0.0f;
    bool first = true;

    if (!n->expanded) {
        if (orient == LayoutOrientation::Horizontal) {
            n->x = levelOffsets[n->depth]; n->y = cursor;
        } else {
            n->x = cursor; n->y = -levelOffsets[n->depth];
        }
        cursor += SIBLING_GAP;
        return;
    }

    for (auto& ch : n->children) {
        assignLinearPositions(ch.get(), cursor, orient, levelOffsets);
        float childCoord = (orient == LayoutOrientation::Horizontal) ? ch->y : ch->x;
        if (first) { firstCoord = lastCoord = childCoord; first = false; }
        else { lastCoord = childCoord; }
    }

    float mid = 0.5f * (firstCoord + lastCoord);
    if (orient == LayoutOrientation::Horizontal) {
        n->x = levelOffsets[n->depth];
        n->y = mid;
    } else {
        n->x = mid;
        n->y = -levelOffsets[n->depth];
    }
}

static void assignAnglesFromLinks(Node* n) {
    if (n->parent) {
        float dx = n->x - n->parent->x;
        float dy = n->y - n->parent->y;
        n->angle = std::atan2(dy, dx);
        n->radius = std::sqrt(dx*dx + dy*dy);
    } else {
        n->angle = 0.0f;
        n->radius = 0.0f;
    }
    if (n->expanded) for (auto& ch : n->children) assignAnglesFromLinks(ch.get());
}

static void computeLayout() {
    computeDepthAndLeaves(g_root.get(), 0);

    // Reserve enough distance at each depth for the longest capsule in that
    // tier, then leave LEVEL_GAP clear before the next tier begins.
    std::vector<float> maxLengthByDepth;
    std::vector<Node*> stack;
    stack.push_back(g_root.get());
    while (!stack.empty()) {
        Node* n = stack.back(); stack.pop_back();
        if (int(maxLengthByDepth.size()) <= n->depth)
            maxLengthByDepth.resize(n->depth + 1, 0.0f);
        maxLengthByDepth[n->depth] = std::max(maxLengthByDepth[n->depth], capsuleLength(n));
        if (n->expanded) for (auto& ch : n->children) stack.push_back(ch.get());
    }

    std::vector<float> levelOffsets(maxLengthByDepth.size(), 0.0f);
    for (size_t d = 1; d < levelOffsets.size(); ++d)
        levelOffsets[d] = levelOffsets[d - 1] + maxLengthByDepth[d - 1] + LEVEL_GAP;

    float cursor = 0.0f;
    assignLinearPositions(g_root.get(), cursor, g_layout, levelOffsets);

    // Recenter around the bounds of the capsules, not just their start points.
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    float halfH = 0.5f * capsuleHeight();
    stack.push_back(g_root.get());
    while (!stack.empty()) {
        Node* n = stack.back(); stack.pop_back();
        float length = capsuleLength(n);
        if (g_layout == LayoutOrientation::Horizontal && length > 0.0f) {
            minX = std::min(minX, n->x);
            maxX = std::max(maxX, n->x + length);
            minY = std::min(minY, n->y - halfH);
            maxY = std::max(maxY, n->y + halfH);
        } else if (g_layout == LayoutOrientation::Vertical && length > 0.0f) {
            minX = std::min(minX, n->x - halfH);
            maxX = std::max(maxX, n->x + halfH);
            minY = std::min(minY, n->y - length);
            maxY = std::max(maxY, n->y);
        } else {
            minX = std::min(minX, n->x); maxX = std::max(maxX, n->x);
            minY = std::min(minY, n->y); maxY = std::max(maxY, n->y);
        }
        if (n->expanded) for (auto& ch : n->children) stack.push_back(ch.get());
    }
    float cx = 0.5f * (minX + maxX);
    float cy = 0.5f * (minY + maxY);

    stack.push_back(g_root.get());
    while (!stack.empty()) {
        Node* n = stack.back(); stack.pop_back();
        n->x -= cx;
        n->y -= cy;
        if (n->expanded) for (auto& ch : n->children) stack.push_back(ch.get());
    }

    assignAnglesFromLinks(g_root.get());
}

// ---------------------------- Link Drawing ----------------------------

static void bezier3(float p0x, float p0y,
                    float p1x, float p1y,
                    float p2x, float p2y,
                    float p3x, float p3y,
                    float t,
                    float& outx, float& outy)
{
    float u = 1.0f - t;
    float b0 = u*u*u;
    float b1 = 3*u*u*t;
    float b2 = 3*u*t*t;
    float b3 = t*t*t;
    outx = b0*p0x + b1*p1x + b2*p2x + b3*p3x;
    outy = b0*p0y + b1*p1y + b2*p2y + b3*p3y;
}

static void linkEndpoints(const Node* parent, const Node* child,
                          float& p0x, float& p0y, float& p3x, float& p3y) {
    float ux, uy;
    hierarchyAxis(ux, uy);

    // Outgoing edges leave the endpoint of the parent capsule. Incoming edges
    // stop at the start point of the child capsule.
    float parentLength = capsuleLength(parent);
    p0x = parent->x + ux * parentLength;
    p0y = parent->y + uy * parentLength;
    p3x = child->x;
    p3y = child->y;
}

static void drawLinkStraight(const Node* parent, const Node* child) {
    float p0x, p0y, p3x, p3y;
    linkEndpoints(parent, child, p0x, p0y, p3x, p3y);
    glBegin(GL_LINES);
    glVertex2f(p0x, p0y);
    glVertex2f(p3x, p3y);
    glEnd();
}

static void drawLinkBezier(const Node* parent, const Node* child) {
    float p0x, p0y, p3x, p3y;
    linkEndpoints(parent, child, p0x, p0y, p3x, p3y);

    float bend = BEZIER_BEND_FACTOR * LEVEL_GAP;
    float p1x, p1y, p2x, p2y;

    if (g_layout == LayoutOrientation::Horizontal) {
        p1x = p0x + bend; p1y = p0y;
        p2x = p3x - bend; p2y = p3y;
    } else {
        p1x = p0x; p1y = p0y - bend;
        p2x = p3x; p2y = p3y + bend;
    }

    glBegin(GL_LINE_STRIP);
    for (int i = 0; i <= BEZIER_SAMPLES; ++i) {
        float t = float(i) / float(BEZIER_SAMPLES);
        float x, y;
        bezier3(p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y, t, x, y);
        glVertex2f(x, y);
    }
    glEnd();
}

static void drawEdgesRecursive(const Node* n) {
    if (!n->expanded) return;
    for (const auto& ch : n->children) {
        glColor4f(0.45f, 0.45f, 0.45f, 0.55f);
        glLineWidth(1.0f);

        if (LINKS_CURVED) drawLinkBezier(n, ch.get());
        else              drawLinkStraight(n, ch.get());

        drawEdgesRecursive(ch.get());
    }
}

static void drawLabelsRecursive(const Node* n) {
    if (labelIsVisible(n)) {
        float scale = LABEL_STROKE_SCALE;
        float length = capsuleLength(n);
        float height = capsuleHeight();

        // The capsule always runs from the node's start point in the hierarchy
        // direction, regardless of the readability flip applied to the text.
        drawCapsule(n->x, n->y, length, height);

        float baseAngleDeg = (g_layout == LayoutOrientation::Vertical) ? -90.0f : 0.0f;
        float anglePassed = baseAngleDeg;
        float screenAngleDeg = anglePassed;
        while (screenAngleDeg > 180.0f) screenAngleDeg -= 360.0f;
        while (screenAngleDeg <= -180.0f) screenAngleDeg += 360.0f;

        TextAlign labelAlign = TextAlign::Start;
        if (screenAngleDeg > 90.0f) {
            anglePassed -= 180.0f;
            labelAlign = TextAlign::End;
        } else if (screenAngleDeg < -90.0f) {
            anglePassed += 180.0f;
            labelAlign = TextAlign::End;
        }

        // Put the text just inside the capsule's start boundary.  If the text
        // flips, End alignment makes it continue toward the capsule endpoint
        // while remaining readable.
        float ux, uy;
        hierarchyAxis(ux, uy);
        float ax = n->x + ux * CAPSULE_PAD_X;
        float ay = n->y + uy * CAPSULE_PAD_X;

        float textHeight = STROKE_FONT_HEIGHT * scale;
        float baselineOffset = -0.5f * textHeight;
        float a = anglePassed * float(M_PI) / 180.0f;
        ax += -std::sin(a) * baselineOffset;
        ay +=  std::cos(a) * baselineOffset;

        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        drawStrokeStringRotatedAligned(ax, ay, anglePassed, scale,
                                       LABEL_STROKE_FONT, n->text, labelAlign);
    }

    if (n->expanded) for (const auto& ch : n->children) drawLabelsRecursive(ch.get());
}

static constexpr float DISC_RADIUS = 3.5f;
static constexpr float DISC_GAP = 2.5f;

// Place the circle just beyond the capsule endpoint along the hierarchy:
// to the right in horizontal mode and directly below in vertical mode.
// Drawing and mouse hit-testing both use this same center.
static void disclosureCircleCenter(const Node* n, float& cx, float& cy) {
    float ux, uy;
    hierarchyAxis(ux, uy);
    float distance = capsuleLength(n) + DISC_GAP + DISC_RADIUS;
    cx = n->x + ux * distance;
    cy = n->y + uy * distance;
}

static void drawDisclosureCirclesRecursive(const Node* n) {
    if (!n->children.empty() && labelIsVisible(n)) {
        float cx, cy;
        disclosureCircleCenter(n, cx, cy);
        glColor4f(0.12f, 0.12f, 0.12f, 1.0f);
        glBegin(GL_TRIANGLE_FAN);
        glVertex2f(cx, cy);
        for (int i = 0; i <= 16; ++i) {
            float a = 2.0f * float(M_PI) * float(i) / 16.0f;
            glVertex2f(cx + DISC_RADIUS * std::cos(a), cy + DISC_RADIUS * std::sin(a));
        }
        glEnd();
    }
    if (n->expanded) for (const auto& ch : n->children) drawDisclosureCirclesRecursive(ch.get());
}

static Node* disclosureCircleAt(Node* n, float x, float y) {
    if (!n->children.empty() && labelIsVisible(n)) {
        float cx, cy;
        disclosureCircleCenter(n, cx, cy);
        float dx = x - cx, dy = y - cy;
        if (dx * dx + dy * dy <= DISC_RADIUS * DISC_RADIUS) return n;
    }
    if (n->expanded) {
        for (auto& ch : n->children) {
            if (Node* hit = disclosureCircleAt(ch.get(), x, y)) return hit;
        }
    }
    return nullptr;
}

static void setupOrtho() {
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();

    float aspect = (g_winH != 0) ? float(g_winW) / float(g_winH) : 1.0f;
    float halfH = BASE_HALF_H / g_zoom;
    float halfW = halfH * aspect;

    glOrtho(-halfW, halfW, -halfH, halfH, -1, 1);

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glTranslatef(-g_panX, -g_panY, 0.0f);
}

static void display() {
    glClearColor(1,1,1,1);
    glClear(GL_COLOR_BUFFER_BIT);

    setupOrtho();

    drawEdgesRecursive(g_root.get());
    drawLabelsRecursive(g_root.get());
    drawDisclosureCirclesRecursive(g_root.get());

    glutSwapBuffers();
}

static void idle() { }

static void reshape(int w, int h) {
    g_winW = std::max(1, w);
    g_winH = std::max(1, h);
    glViewport(0, 0, g_winW, g_winH);
    glutPostRedisplay();
}

static void keyboard(unsigned char key, int, int) {
    if (key == 27) std::exit(0); // ESC

    if (key == '+' || key == '=') g_zoom = std::min(20.0f, g_zoom * 1.1f);
    if (key == '-' || key == '_') g_zoom = std::max(0.1f,  g_zoom * 0.9f);

    if (key == 'l' || key == 'L') { LABEL_LEAVES_ONLY = !LABEL_LEAVES_ONLY; computeLayout(); }
    if (key == 'v' || key == 'V') { g_layout = LayoutOrientation::Horizontal; computeLayout(); }
    if (key == 'h' || key == 'H') { g_layout = LayoutOrientation::Vertical; computeLayout(); }
    if (key == 'e' || key == 'E') { setExpandedRecursive(g_root.get(), true); computeLayout(); }
    if (key == 'c' || key == 'C') { setExpandedRecursive(g_root.get(), false); computeLayout(); }

    if (key == 'f' || key == 'F') {
        if (!g_fullscreen) {
            g_fullscreen = true; g_winW_prev = g_winW; g_winH_prev = g_winH;
            g_winX = glutGet(GLUT_WINDOW_X); g_winY = glutGet(GLUT_WINDOW_Y);
            glutFullScreen();
        } else {
            g_fullscreen = false; glutReshapeWindow(g_winW_prev, g_winH_prev);
            glutPositionWindow(g_winX, g_winY);
        }
    }
    glutPostRedisplay();
}

static void mouse(int button, int state, int x, int y) {
    if (button == GLUT_MIDDLE_BUTTON) {
        if (state == GLUT_DOWN) { g_dragMode = DragMode::Pan; g_lastMouseX = x; g_lastMouseY = y; }
        else if (g_dragMode == DragMode::Pan) g_dragMode = DragMode::None;
    }

    if (state == GLUT_DOWN && button == GLUT_LEFT_BUTTON) {
        float aspect = (g_winH != 0) ? float(g_winW) / float(g_winH) : 1.0f;
        float halfH = BASE_HALF_H / g_zoom;
        float halfW = halfH * aspect;
        // Convert window pixels to unrotated world coordinates used by the graph.
        float worldX = -halfW + 2.0f * halfW * float(x) / float(std::max(1, g_winW)) + g_panX;
        float worldY =  halfH - 2.0f * halfH * float(y) / float(std::max(1, g_winH)) + g_panY;
        if (Node* hit = disclosureCircleAt(g_root.get(), worldX, worldY)) {
            hit->expanded = !hit->expanded;
            computeLayout();
            glutPostRedisplay();
            return;
        }
    }

    // Right-click does not initiate rotation.  Button values 3/4 remain wheel zoom events in GLUT.
    if (state == GLUT_DOWN) {
        if (button == 3) { g_zoom = std::min(20.0f, g_zoom * 1.1f); glutPostRedisplay(); }
        else if (button == 4) { g_zoom = std::max(0.1f, g_zoom * 0.9f); glutPostRedisplay(); }
    }
}

static void motion(int x, int y) {
    if (g_dragMode != DragMode::Pan) return;
    int dx = x - g_lastMouseX, dy = y - g_lastMouseY;
    float viewHalfH = BASE_HALF_H / g_zoom;
    float worldPerPixel = (2.0f * viewHalfH) / float(std::max(1, g_winH));
    g_panX -= float(dx) * worldPerPixel;
    g_panY += float(dy) * worldPerPixel;
    g_lastMouseX = x; g_lastMouseY = y;
    glutPostRedisplay();
}

int main(int argc, char** argv) {
    const char* path = (argc >= 2) ? argv[1] : "sample.mm";

    g_root = loadFreeMind(path);
    if (!g_root) return 1;

    glutInit(&argc, argv);
    computeLayout();
    glutInitDisplayMode(GLUT_DOUBLE | GLUT_RGBA);
    glutInitWindowSize(g_winW, g_winH);
    glutInitWindowPosition(g_winX, g_winY);
    glutCreateWindow("Linear Hierarchy");

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);

    glutDisplayFunc(display);
    glutReshapeFunc(reshape);
    glutKeyboardFunc(keyboard);
    glutMouseFunc(mouse);
    glutMotionFunc(motion);
    glutIdleFunc(idle);

    glutMainLoop();
    return 0;
}
