// Stands in for Blender on Android, which has no Blender: reads the command line Model3DEngine gives it
//   --background --factory-startup --python <script> -- --input <file> --output <file> [--scale n] ...
// and answers with the same MAGNIFY_RESULT_OK / MAGNIFY_RESULT_ERROR line.
//
// As in Blender, one unit is a metre, Z is up while the model is edited, STL and PLY are read and written as
// they are, and OBJ, FBX, glTF and COLLADA have Y up.
#include <assimp/Exporter.hpp>
#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <meshoptimizer.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Options {
    std::string input, output;
    std::map<std::string, double> numbers{{"--scale", 1.0}, {"--rotate-x", 0.0}, {"--rotate-y", 0.0}, {"--rotate-z", 0.0}, {"--decimate-ratio", 1.0}};
    bool center = false;
};

Options parse(int argc, char** argv)
{
    Options options;
    int i = 1;
    while (i < argc && std::strcmp(argv[i], "--") != 0) ++i;
    for (++i; i < argc; ++i) {
        const std::string name = argv[i];
        if (name == "--center") options.center = true;
        else if (i + 1 >= argc) throw std::runtime_error("Missing value for " + name);
        else if (name == "--input") options.input = argv[++i];
        else if (name == "--output") options.output = argv[++i];
        else if (const auto number = options.numbers.find(name); number != options.numbers.end()) number->second = std::stod(argv[++i]);
        else throw std::runtime_error("Unknown option " + name);
    }
    if (options.input.empty() || options.output.empty()) throw std::runtime_error("--input and --output are required");
    return options;
}

std::string extensionOf(const std::string& path)
{
    const size_t dot = path.find_last_of("./");
    std::string extension = dot == std::string::npos || path[dot] != '.' ? "" : path.substr(dot + 1);
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return extension;
}

bool hasZUp(const std::string& extension) { return extension == "stl" || extension == "ply"; }

// Metres per unit in the scenes Assimp reads and writes.
float unitOf(const std::string& extension) { return extension == "fbx" ? 0.01f : 1.0f; }

aiMatrix4x4 scaling(float factor)
{
    aiMatrix4x4 matrix;
    return aiMatrix4x4::Scaling(aiVector3D(factor), matrix);
}

aiMatrix4x4 rotation(char axis, double degrees)
{
    const float angle = float(degrees * 3.14159265358979323846 / 180.0);
    aiMatrix4x4 matrix;
    if (axis == 'x') return aiMatrix4x4::RotationX(angle, matrix);
    if (axis == 'y') return aiMatrix4x4::RotationY(angle, matrix);
    return aiMatrix4x4::RotationZ(angle, matrix);
}

void extend(const aiScene& scene, const aiNode& node, const aiMatrix4x4& parent, aiVector3D& low, aiVector3D& high)
{
    const aiMatrix4x4 world = parent * node.mTransformation;
    for (unsigned i = 0; i < node.mNumMeshes; ++i) {
        const aiMesh& mesh = *scene.mMeshes[node.mMeshes[i]];
        for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
            const aiVector3D point = world * mesh.mVertices[v];
            for (unsigned axis = 0; axis < 3; ++axis) {
                low[axis] = std::min(low[axis], point[axis]);
                high[axis] = std::max(high[axis], point[axis]);
            }
        }
    }
    for (unsigned i = 0; i < node.mNumChildren; ++i) extend(scene, *node.mChildren[i], world, low, high);
}

// Keeps the elements `used` names, in that order.
template <typename T>
void keep(T*& values, const std::vector<unsigned>& used)
{
    if (!values) return;
    T* kept = new T[used.size()];
    for (size_t i = 0; i < used.size(); ++i) kept[i] = values[used[i]];
    delete[] values;
    values = kept;
}

void decimate(aiMesh& mesh, double ratio)
{
    std::vector<unsigned> indices;
    std::vector<aiFace> others;  // points and lines stay
    for (unsigned f = 0; f < mesh.mNumFaces; ++f) {
        const aiFace& face = mesh.mFaces[f];
        if (face.mNumIndices == 3) indices.insert(indices.end(), face.mIndices, face.mIndices + 3);
        else others.push_back(face);
    }
    if (indices.empty()) return;
    const size_t target = std::max<size_t>(1, size_t(std::lround(double(indices.size() / 3) * ratio))) * 3;
    std::vector<unsigned> reduced(indices.size());
    // Permissive: hard edges and texture seams would otherwise hold back every collapse of a faceted model.
    size_t count = 0;
    for (const unsigned mode : {0u, unsigned(meshopt_SimplifyPermissive)}) {
        count = meshopt_simplify(reduced.data(), indices.data(), indices.size(), &mesh.mVertices[0].x, mesh.mNumVertices, sizeof(aiVector3D),
                                 target, std::numeric_limits<float>::max(), mode, nullptr);
        if (count <= target + target / 10) break;
    }
    if (count == 0) return;
    reduced.resize(count);

    // Vertices no longer used go away, except where bones and shape keys refer to them.
    if (!mesh.HasBones() && mesh.mNumAnimMeshes == 0) {
        std::vector<unsigned> position(mesh.mNumVertices, ~0u), used;
        const auto place = [&](unsigned& index) {
            if (position[index] == ~0u) {
                position[index] = unsigned(used.size());
                used.push_back(index);
            }
            index = position[index];
        };
        for (unsigned& index : reduced) place(index);
        for (aiFace& face : others)
            for (unsigned i = 0; i < face.mNumIndices; ++i) place(face.mIndices[i]);
        keep(mesh.mVertices, used);
        keep(mesh.mNormals, used);
        keep(mesh.mTangents, used);
        keep(mesh.mBitangents, used);
        for (auto& colors : mesh.mColors) keep(colors, used);
        for (auto& coordinates : mesh.mTextureCoords) keep(coordinates, used);
        mesh.mNumVertices = unsigned(used.size());
    }

    auto* faces = new aiFace[count / 3 + others.size()];
    for (size_t f = 0; f < count / 3; ++f) {
        faces[f].mNumIndices = 3;
        faces[f].mIndices = new unsigned[3]{reduced[f * 3], reduced[f * 3 + 1], reduced[f * 3 + 2]};
    }
    std::copy(others.begin(), others.end(), faces + count / 3);
    delete[] mesh.mFaces;
    mesh.mFaces = faces;
    mesh.mNumFaces = unsigned(count / 3 + others.size());
}

// OBJ cannot hold pictures: they are written next to it.
void writeTextures(aiScene& scene, const std::string& output)
{
    const std::string base = output.substr(0, output.size() - 4);
    std::map<std::string, std::string> names;
    for (unsigned i = 0; i < scene.mNumTextures; ++i) {
        const aiTexture& texture = *scene.mTextures[i];
        if (texture.mHeight != 0) continue;  // raw pixels, which these formats do not produce
        const std::string file = base + "-texture" + std::to_string(i + 1) + "." + (texture.achFormatHint[0] ? texture.achFormatHint : "png");
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(texture.pcData), texture.mWidth);
        if (!out) throw std::runtime_error("Could not write " + file);
        names["*" + std::to_string(i)] = file.substr(file.find_last_of('/') + 1);
        if (texture.mFilename.length) names[texture.mFilename.C_Str()] = names["*" + std::to_string(i)];
    }
    for (unsigned m = 0; m < scene.mNumMaterials; ++m) {
        for (int type = aiTextureType_NONE; type <= AI_TEXTURE_TYPE_MAX; ++type) {
            const auto kind = aiTextureType(type);
            for (unsigned n = 0; n < scene.mMaterials[m]->GetTextureCount(kind); ++n) {
                aiString path;
                if (scene.mMaterials[m]->GetTexture(kind, n, &path) != aiReturn_SUCCESS) continue;
                const auto name = names.find(path.C_Str());
                if (name == names.end()) continue;
                const aiString replacement(name->second);
                scene.mMaterials[m]->AddProperty(&replacement, AI_MATKEY_TEXTURE(kind, n));
            }
        }
    }
}

struct Instance {
    const aiMesh* mesh;
    aiMatrix4x4 world;
};

void collect(const aiScene& scene, const aiNode& node, const aiMatrix4x4& parent, std::vector<Instance>& instances)
{
    const aiMatrix4x4 world = parent * node.mTransformation;
    for (unsigned i = 0; i < node.mNumMeshes; ++i) instances.push_back({scene.mMeshes[node.mMeshes[i]], world});
    for (unsigned i = 0; i < node.mNumChildren; ++i) collect(scene, *node.mChildren[i], world, instances);
}

// Assimp's own PLY writer describes colors differently from how it stores them, and leaves out texture coordinates.
void writePly(const aiScene& scene, const std::string& path)
{
    std::vector<Instance> instances;
    collect(scene, *scene.mRootNode, aiMatrix4x4(), instances);
    bool normals = true, coordinates = false, colors = false;
    unsigned vertices = 0, triangles = 0;
    for (const Instance& instance : instances) {
        const aiMesh& mesh = *instance.mesh;
        normals = normals && mesh.HasNormals();
        coordinates = coordinates || mesh.HasTextureCoords(0);
        colors = colors || mesh.HasVertexColors(0);
        vertices += mesh.mNumVertices;
        for (unsigned f = 0; f < mesh.mNumFaces; ++f) triangles += mesh.mFaces[f].mNumIndices == 3;
    }
    std::ofstream out(path, std::ios::binary);
    out << "ply\nformat binary_little_endian 1.0\nelement vertex " << vertices << "\nproperty float x\nproperty float y\nproperty float z\n";
    if (normals) out << "property float nx\nproperty float ny\nproperty float nz\n";
    if (coordinates) out << "property float s\nproperty float t\n";
    if (colors) out << "property uchar red\nproperty uchar green\nproperty uchar blue\nproperty uchar alpha\n";
    out << "element face " << triangles << "\nproperty list uchar uint vertex_indices\nend_header\n";
    const auto put = [&out](const auto* values, size_t count) { out.write(reinterpret_cast<const char*>(values), std::streamsize(sizeof(*values) * count)); };
    for (const Instance& instance : instances) {
        const aiMesh& mesh = *instance.mesh;
        aiMatrix3x3 turn(instance.world);
        turn.Inverse().Transpose();
        for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
            const aiVector3D point = instance.world * mesh.mVertices[v];
            put(&point.x, 3);
            if (normals) {
                const aiVector3D normal = (turn * mesh.mNormals[v]).NormalizeSafe();
                put(&normal.x, 3);
            }
            const aiVector3D coordinate = mesh.HasTextureCoords(0) ? mesh.mTextureCoords[0][v] : aiVector3D();
            if (coordinates) put(&coordinate.x, 2);
            if (!colors) continue;
            const aiColor4D color = mesh.HasVertexColors(0) ? mesh.mColors[0][v] : aiColor4D(1, 1, 1, 1);
            unsigned char bytes[4];
            for (unsigned c = 0; c < 4; ++c) bytes[c] = static_cast<unsigned char>(std::lround(std::clamp(color[c], 0.0f, 1.0f) * 255.0f));
            put(bytes, 4);
        }
    }
    unsigned first = 0;
    for (const Instance& instance : instances) {
        const aiMesh& mesh = *instance.mesh;
        for (unsigned f = 0; f < mesh.mNumFaces; ++f) {
            if (mesh.mFaces[f].mNumIndices != 3) continue;
            const unsigned* index = mesh.mFaces[f].mIndices;
            const unsigned face[3]{first + index[0], first + index[1], first + index[2]};
            out.put(3);
            put(face, 3);
        }
        first += mesh.mNumVertices;
    }
    out.close();
    if (!out) throw std::runtime_error("Could not write " + path);
}

void convert(const Options& options)
{
    const std::string from = extensionOf(options.input), to = extensionOf(options.output);
    const std::map<std::string, const char*> formats{{"obj", "obj"}, {"fbx", "fbx"}, {"glb", "glb2"}, {"gltf", "gltf2"}, {"stl", "stlb"}, {"ply", ""}, {"dae", "collada"}};
    if (!formats.count(from)) throw std::runtime_error("Unsupported input format: ." + from);
    if (!formats.count(to)) throw std::runtime_error("Unsupported output format: ." + to);

    Assimp::Importer importer;
    unsigned steps = aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_EmbedTextures;
    if (from == "dae") steps |= aiProcess_GlobalScale;
    if (!importer.ReadFile(options.input, steps)) throw std::runtime_error(importer.GetErrorString());
    aiScene* scene = importer.GetOrphanedScene();
    struct Owner {
        aiScene* scene;
        ~Owner() { delete scene; }
    } owner{scene};
    if (!scene->HasMeshes()) throw std::runtime_error("No mesh data found after import");
    // FBX files would be written with the axes and units of the file that was read.
    delete scene->mMetaData;
    scene->mMetaData = nullptr;

    const double ratio = std::clamp(options.numbers.at("--decimate-ratio"), 0.01, 1.0);
    if (ratio < 1.0)
        for (unsigned i = 0; i < scene->mNumMeshes; ++i) decimate(*scene->mMeshes[i], ratio);

    aiMatrix4x4 edit = scaling(unitOf(from));
    if (!hasZUp(from)) edit = rotation('x', 90) * edit;
    edit = scaling(float(options.numbers.at("--scale"))) * edit;
    edit = rotation('z', options.numbers.at("--rotate-z")) * rotation('y', options.numbers.at("--rotate-y")) * rotation('x', options.numbers.at("--rotate-x")) * edit;
    if (options.center) {
        aiVector3D low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
        extend(*scene, *scene->mRootNode, edit, low, high);
        aiMatrix4x4 move;
        aiMatrix4x4::Translation((low + high) * -0.5f, move);
        edit = move * edit;
    }
    if (!hasZUp(to)) edit = rotation('x', -90) * edit;
    edit = scaling(1.0f / unitOf(to)) * edit;
    // FBX files have no place for a transformation of the root, so it goes on a node below a new one.
    aiNode* model = scene->mRootNode;
    model->mTransformation = edit * model->mTransformation;
    scene->mRootNode = new aiNode("Scene");
    scene->mRootNode->addChildren(1, &model);

    if (to == "obj") writeTextures(*scene, options.output);
    if (to == "ply") {
        writePly(*scene, options.output);
    } else {
        Assimp::Exporter exporter;
        if (exporter.Export(scene, formats.at(to), options.output) != aiReturn_SUCCESS) throw std::runtime_error(exporter.GetErrorString());
    }

    unsigned vertices = 0, faces = 0;
    for (unsigned i = 0; i < scene->mNumMeshes; ++i) {
        vertices += scene->mMeshes[i]->mNumVertices;
        faces += scene->mMeshes[i]->mNumFaces;
    }
    std::printf("MAGNIFY_RESULT_OK verts=%u faces=%u\n", vertices, faces);
}

}  // namespace

int main(int argc, char** argv)
{
    try {
        convert(parse(argc, argv));
        return 0;
    } catch (const std::exception& error) {
        std::printf("MAGNIFY_RESULT_ERROR %s\n", error.what());
        return 1;
    }
}
