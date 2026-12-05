#include "camera/Camera.hpp"
#include "terrain/TerrainNoiseCPU.hpp"
#include "renderer/StructureRenderer.hpp"
#include "renderer/FoliageRenderer.hpp"
#include <algorithm>
#include <cmath>

Camera::Camera(glm::vec3 position, float fov)
    : m_position(position), m_fov(fov), m_isMouseCaptured(true) {
    updateVectors();
}

void Camera::updateVectors() {
    glm::vec3 front;
    front.x = std::cos(glm::radians(m_yaw)) * std::cos(glm::radians(m_pitch));
    front.y = std::sin(glm::radians(m_pitch));
    front.z = std::sin(glm::radians(m_yaw)) * std::cos(glm::radians(m_pitch));
    m_forward = glm::normalize(front);

    m_right = glm::normalize(glm::cross(m_forward, EngineConstants::Camera::WORLD_UP));
    m_up = glm::normalize(glm::cross(m_right, m_forward));
}

void Camera::update(float deltaTime, GLFWwindow* window) {
    float speed = m_moveSpeed * deltaTime;
    if (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) {
        speed *= EngineConstants::Camera::TURBO_MULTIPLIER;
    }

    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) {
        m_position += m_forward * speed;
    }
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) {
        m_position -= m_forward * speed;
    }
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) {
        m_position -= m_right * speed;
    }
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) {
        m_position += m_right * speed;
    }
    if (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS) {
        m_position += EngineConstants::Camera::WORLD_UP * speed;
    }
    if (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) {
        m_position -= EngineConstants::Camera::WORLD_UP * speed;
    }
}

void Camera::setMode(CameraMode mode, const TerrainConfig& config, const StructureRenderer* structures) {
    if (m_mode == mode) return;
    m_mode = mode;
    m_verticalVelocity = 0.0f;
    m_coyoteTimer = 0.0f;
    m_bobPhase = 0.0f;
    m_bobOffset = 0.0f;
    m_landingDip = 0.0f;
    m_jumpWasDown = false;
    m_currentEyeHeight = 1.75f;
    if (m_mode == CameraMode::Player) {
        snapToGround(config, structures);
    }
}

void Camera::snapToGround(const TerrainConfig& config, const StructureRenderer* structures) {
    glm::vec2 xz(m_position.x, m_position.z);
    float terrainY = TerrainNoiseCPU::sampleHeight(xz, config);
    float deckY = -100000.0f;
    bool onStruct = false;
    glm::vec3 feetPos(xz.x, std::max(terrainY, config.waterHeight - 1.15f), xz.y);
    if (structures && config.showStructures) {
        structures->resolvePlayerCollision(feetPos, 0.45f, 4.0f, deckY, onStruct);
    }
    float floorY = std::max(terrainY, deckY);
    if (!onStruct && floorY < config.waterHeight - 1.15f) {
        floorY = config.waterHeight - 1.15f;
    }
    feetPos.y = floorY;
    m_verticalVelocity = 0.0f;
    m_position = glm::vec3(feetPos.x, feetPos.y + m_currentEyeHeight, feetPos.z);
    m_playerState.grounded = true;
    m_playerState.onStructure = onStruct;
    m_playerState.groundHeight = std::max(terrainY, deckY);
}

void Camera::updatePlayer(
    float deltaTime,
    GLFWwindow* window,
    const TerrainConfig& config,
    const StructureRenderer* structures,
    const FoliageRenderer* foliage
) {
    float dt = std::clamp(deltaTime, 0.0005f, 0.05f);
    m_headBobEnabled = config.playerHeadBob;

    bool crouch = (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS);
    bool sprint = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) && !crouch;
    bool jumpDown = (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS);
    bool jumpPressed = jumpDown && !m_jumpWasDown;
    m_jumpWasDown = jumpDown;

    float targetEyeH = crouch ? 1.05f : 1.75f;
    m_currentEyeHeight = glm::mix(m_currentEyeHeight, targetEyeH, 1.0f - std::exp(-12.0f * dt));

    glm::vec3 feetPos(m_position.x, m_position.y - m_currentEyeHeight, m_position.z);

    // Flatten movement basis onto horizontal XZ plane
    glm::vec3 flatForward = glm::vec3(m_forward.x, 0.0f, m_forward.z);
    float ffLen = glm::length(flatForward);
    flatForward = (ffLen > 1e-4f) ? (flatForward / ffLen) : glm::vec3(0.0f, 0.0f, -1.0f);
    glm::vec3 flatRight = glm::normalize(glm::cross(flatForward, EngineConstants::Camera::WORLD_UP));

    glm::vec3 moveDir(0.0f);
    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) moveDir += flatForward;
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) moveDir -= flatForward;
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) moveDir += flatRight;
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) moveDir -= flatRight;
    float moveLen = glm::length(moveDir);
    if (moveLen > 1e-4f) moveDir /= moveLen;

    float terrainY = TerrainNoiseCPU::sampleHeight({feetPos.x, feetPos.z}, config);
    glm::vec3 terrainN = TerrainNoiseCPU::sampleNormal({feetPos.x, feetPos.z}, config);

    float deckY = -100000.0f;
    bool onStruct = false;
    if (structures && config.showStructures) {
        structures->resolvePlayerCollision(feetPos, 0.45f, 0.70f, deckY, onStruct);
    }

    float supportY = std::max(terrainY, deckY);
    bool swimming = (!onStruct) && (config.showWater) && (feetPos.y < config.waterHeight - 1.05f) && (supportY < config.waterHeight - 1.05f);

    float targetSpeed = swimming ? 4.4f : (crouch ? 2.6f : (sprint ? 11.5f : 5.5f));
    glm::vec3 horizVel = moveDir * (moveLen > 1e-4f ? targetSpeed : 0.0f);

    // Prevent climbing sheer vertical cliffs when not on a walkable bridge/stair/deck
    if (!swimming && !onStruct && m_playerState.grounded && terrainN.y < 0.60f) {
        glm::vec2 slopeXZ(terrainN.x, terrainN.z);
        float sLen = glm::length(slopeXZ);
        if (sLen > 1e-4f) {
            slopeXZ /= sLen;
            float intoCliff = glm::dot(glm::vec2(horizVel.x, horizVel.z), -slopeXZ);
            if (intoCliff > 0.0f) {
                horizVel.x += slopeXZ.x * intoCliff;
                horizVel.z += slopeXZ.y * intoCliff;
                // Gentle gravity slide down cliff
                horizVel.x += slopeXZ.x * 2.5f;
                horizVel.z += slopeXZ.y * 2.5f;
            }
        }
    }

    feetPos.x += horizVel.x * dt;
    feetPos.z += horizVel.z * dt;

    // Resolve horizontal collision with solid structures & tree trunks / boulders
    if (structures && config.showStructures) {
        deckY = -100000.0f;
        onStruct = false;
        structures->resolvePlayerCollision(feetPos, 0.45f, 0.70f, deckY, onStruct);
    }
    if (foliage && config.showFoliage) {
        const auto& byType = foliage->getInstancesByType();
        for (size_t type = 0; type < byType.size(); ++type) {
            // Walk freely through grass (6), ferns (9), reeds (10), dwarf shrubs (11)
            if (type == 6u || type == 9u || type == 10u || type == 11u) continue;
            float baseRadius = (type == 4u || type == 5u) ? 1.15f : 0.45f;
            for (const auto& inst : byType[type]) {
                float dx = feetPos.x - inst.posScale.x;
                float dz = feetPos.z - inst.posScale.z;
                if (std::abs(dx) > 3.0f || std::abs(dz) > 3.0f) continue;
                if (feetPos.y > inst.posScale.y + 5.5f * inst.posScale.w || feetPos.y + 1.75f < inst.posScale.y - 1.0f) continue;
                float r = baseRadius * inst.posScale.w + 0.45f;
                float d2 = dx * dx + dz * dz;
                if (d2 < r * r) {
                    float d = std::sqrt(std::max(d2, 1e-6f));
                    float push = r - d;
                    feetPos.x += (dx / d) * push;
                    feetPos.z += (dz / d) * push;
                }
            }
        }
    }

    // Re-evaluate final support floor at post-collision XZ
    terrainY = TerrainNoiseCPU::sampleHeight({feetPos.x, feetPos.z}, config);
    deckY = -100000.0f;
    onStruct = false;
    if (structures && config.showStructures) {
        structures->resolvePlayerCollision(feetPos, 0.45f, 0.70f, deckY, onStruct);
    }
    supportY = std::max(terrainY, deckY);

    if (swimming) {
        float swimTargetY = config.waterHeight - 1.15f;
        if (jumpDown) {
            m_verticalVelocity = 3.8f;
        } else if (crouch) {
            m_verticalVelocity = -3.8f;
        } else {
            float diff = swimTargetY - feetPos.y;
            m_verticalVelocity = glm::mix(m_verticalVelocity, std::clamp(diff * 4.0f, -2.5f, 3.0f), 1.0f - std::exp(-6.0f * dt));
        }
        feetPos.y += m_verticalVelocity * dt;
        if (feetPos.y < supportY) {
            feetPos.y = supportY;
            if (m_verticalVelocity < 0.0f) m_verticalVelocity = 0.0f;
        }
        m_playerState.grounded = false;
        m_coyoteTimer = 0.0f;
    } else {
        if (m_playerState.grounded) {
            m_coyoteTimer = 0.12f;
        } else {
            m_coyoteTimer = std::max(0.0f, m_coyoteTimer - dt);
        }

        if (jumpPressed && m_coyoteTimer > 0.0f) {
            m_verticalVelocity = 7.6f;
            m_playerState.grounded = false;
            m_coyoteTimer = 0.0f;
        } else {
            m_verticalVelocity -= 19.5f * dt;
        }

        float prevVertVel = m_verticalVelocity;
        feetPos.y += m_verticalVelocity * dt;

        bool wasGrounded = m_playerState.grounded;
        if (feetPos.y <= supportY + 0.05f && m_verticalVelocity <= 0.0f) {
            if (!wasGrounded && prevVertVel < -4.5f) {
                m_landingDip = std::min(0.28f, -prevVertVel * 0.018f);
            }
            feetPos.y = supportY;
            m_verticalVelocity = 0.0f;
            m_playerState.grounded = true;
        } else {
            // Stick cleanly when walking down shallow slopes
            if (wasGrounded && m_verticalVelocity <= 0.0f && feetPos.y - supportY < 0.35f) {
                feetPos.y = supportY;
                m_verticalVelocity = 0.0f;
                m_playerState.grounded = true;
            } else {
                m_playerState.grounded = false;
            }
        }
    }

    float actualHorizSpeed = std::sqrt(horizVel.x * horizVel.x + horizVel.z * horizVel.z);
    if (m_headBobEnabled && m_playerState.grounded && actualHorizSpeed > 0.3f) {
        float freq = sprint ? 11.5f : 7.8f;
        m_bobPhase += dt * freq;
        m_bobOffset = std::sin(m_bobPhase) * (sprint ? 0.065f : 0.038f);
    } else {
        m_bobOffset = glm::mix(m_bobOffset, 0.0f, 1.0f - std::exp(-10.0f * dt));
    }
    m_landingDip = glm::mix(m_landingDip, 0.0f, 1.0f - std::exp(-12.0f * dt));

    m_position = glm::vec3(feetPos.x, feetPos.y + m_currentEyeHeight, feetPos.z);

    m_playerState.swimming = swimming;
    m_playerState.underwater = config.showWater && (m_position.y < config.waterHeight);
    m_playerState.crouching = crouch;
    m_playerState.sprinting = sprint && actualHorizSpeed > 0.5f;
    m_playerState.onStructure = onStruct;
    m_playerState.speed = actualHorizSpeed;
    m_playerState.groundHeight = supportY;
}

void Camera::onMouseMove(double xpos, double ypos) {
    if (!m_isMouseCaptured) {
        m_firstMouse = true;
        return;
    }

    if (m_firstMouse) {
        m_lastX = xpos;
        m_lastY = ypos;
        m_firstMouse = false;
    }

    float xoffset = static_cast<float>(xpos - m_lastX) * m_mouseSensitivity;
    float yoffset = static_cast<float>(m_lastY - ypos) * m_mouseSensitivity;

    m_lastX = xpos;
    m_lastY = ypos;

    m_yaw += xoffset;
    m_pitch += yoffset;

    m_pitch = std::clamp(m_pitch, -89.0f, 89.0f);

    updateVectors();
}

void Camera::setAspectRatio(float aspect) {
    m_aspect = aspect;
}

glm::mat4 Camera::getViewMatrix() const {
    glm::vec3 eyePos = m_position;
    if (m_mode == CameraMode::Player && m_headBobEnabled) {
        float swayX = std::cos(m_bobPhase * 0.5f) * 0.020f * std::min(1.0f, m_playerState.speed / 5.5f);
        eyePos += m_right * swayX + glm::vec3(0.0f, m_bobOffset - m_landingDip, 0.0f);
    } else if (m_mode == CameraMode::Player) {
        eyePos.y -= m_landingDip;
    }
    return glm::lookAt(eyePos, eyePos + m_forward, m_up);
}

glm::mat4 Camera::getProjMatrix() const {
    glm::mat4 proj = glm::perspective(glm::radians(m_fov), m_aspect, m_near, m_far);
    proj[1][1] *= -1.0f;
    return proj;
}

glm::mat4 Camera::getViewProjMatrix() const {
    return getProjMatrix() * getViewMatrix();
}
