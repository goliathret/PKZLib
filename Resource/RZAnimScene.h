#pragma once
#include "RZAnimEdit.h"
#include <array>
#include <string>
#include <vector>

// An animation with its skeleton and a body, as a file for other programs: glTF 2.0 (.glb), which Blender and
// most others read and write, and beside it a text file with what glTF has no place for: the name, which bones
// the clip moves, its events, morphs and bounds.
//
//     hang.glb          skeleton, body and the movement of the bones, a value for each frame
//     hang.anim.json    everything else
//
// The game's space is left handed, glTF is right handed. So x has the other sign in both files.
class RZAnimScene
{
public:
    // A part of the body. Joints are indices of bones in the skeleton. Only for the eyes: nothing of it goes back
    // into a package.
    struct Mesh
    {
        std::string name;
        std::vector<float> positions, normals, texcoords; // 3, 3 and 2 for each vertex, texcoords may be empty
        std::vector<std::array<uint16_t, 4>> joints;
        std::vector<std::array<float, 4>> weights;
        std::vector<uint32_t> indices; // counterclockwise from outside, for x as in the game
    };

    RZAnimEdit clip;
    RZHierarchy skeleton;
    std::vector<Mesh> body;
    // What was not as expected in a file, but could be read anyway.
    std::vector<std::string> warnings;

    // Writes both files. Without a body, the skeleton gets one of its own, as many programs only show bones that
    // move something.
    void Save(const std::string& path) const;
    // Reads .glb or .gltf, from any program. Bones are found by their names. When a program has turned the bones
    // of the rest pose, as Blender does with some settings, that is taken out again.
    static RZAnimScene Load(const std::string& path);

    // The text file that belongs to a scene.
    static std::string DescriptionPath(const std::string& path);
};
