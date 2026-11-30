#include "GfxWorldProbeDumperT6.h"

#include "Utils/Logging/Log.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <ostream>

using namespace T6;

namespace
{
    constexpr unsigned SAMPLE_VERTEX_COUNT = 8;
    constexpr unsigned SAMPLE_SURFACE_COUNT = 24;
    constexpr unsigned VERTICES_TESTED_PER_SURFACE = 8;
    // Slack when checking a decoded position against a surface's bounds
    constexpr float BOUNDS_SLACK = 1.0f;

    const char* MaterialName(const Material* material)
    {
        return material && material->info.name ? material->info.name : "<none>";
    }

    void HexDumpVertex(std::ostream& out, const uint8_t* data, const size_t size, const size_t offset, const size_t stride)
    {
        out << std::format("  @{:#010x}:", offset);
        for (auto i = 0u; i < stride && offset + i < size; i++)
            out << std::format(" {:02x}", data[offset + i]);
        out << "\n            as float:";
        for (auto i = 0u; i + 4 <= stride && offset + i + 4 <= size; i += 4)
        {
            float f;
            std::memcpy(&f, &data[offset + i], sizeof(f));
            out << std::format(" {:.4g}", f);
        }
        out << "\n";
    }

    bool ReadVec3(const uint8_t* data, const size_t size, const size_t offset, float (&out)[3])
    {
        if (!data || offset + 12 > size)
            return false;
        std::memcpy(out, &data[offset], 12);
        return true;
    }

    bool InBounds(const float (&p)[3], const srfTriangles_t& tris)
    {
        for (auto i = 0u; i < 3; i++)
        {
            if (p[i] < tris.mins.v[i] - BOUNDS_SLACK || p[i] > tris.maxs.v[i] + BOUNDS_SLACK)
                return false;
        }
        return true;
    }

    struct HypothesisResult
    {
        unsigned tested = 0;
        unsigned hits = 0;
    };

    // Hypothesis: vertex i of a surface is at baseOffset(surface) + i * stride + positionOffset in vd0.
    template<typename BaseOffsetFunc>
    HypothesisResult TestPositions(const GfxWorld& world, const size_t stride, const size_t positionOffset, BaseOffsetFunc baseOffset)
    {
        HypothesisResult result;
        const auto& draw = world.draw;
        const auto* data = reinterpret_cast<const uint8_t*>(draw.vd0.data);

        for (auto s = 0; s < world.surfaceCount; s++)
        {
            const auto& tris = world.dpvs.surfaces[s].tris;
            const auto count = std::min<unsigned>(tris.vertexCount, VERTICES_TESTED_PER_SURFACE);
            for (auto i = 0u; i < count; i++)
            {
                float p[3];
                result.tested++;
                if (ReadVec3(data, draw.vertexDataSize0, baseOffset(tris) + i * stride + positionOffset, p) && InBounds(p, tris))
                    result.hits++;
            }
        }
        return result;
    }

    void WriteProbe(std::ostream& out, const GfxWorld& world)
    {
        const auto& draw = world.draw;
        const auto vertexCount = draw.vertexCount;

        out << std::format("GfxWorld probe: {} (base {})\n\n", world.name ? world.name : "", world.baseName ? world.baseName : "");
        out << "== Counts\n";
        out << std::format("planes {} nodes {} surfaces {} cells {} brush models {}\n",
                           world.planeCount,
                           world.nodeCount,
                           world.surfaceCount,
                           world.dpvsPlanes.cellCount,
                           world.modelCount);
        out << std::format("static models {} static surfaces {} primary lights {} lightmaps {} reflection probes {}\n",
                           world.dpvs.smodelCount,
                           world.dpvs.staticSurfaceCount,
                           world.primaryLightCount,
                           draw.lightmapCount,
                           draw.reflectionProbeCount);
        out << std::format("vertices {} vd0 bytes {} vd1 bytes {} indices {}\n", vertexCount, draw.vertexDataSize0, draw.vertexDataSize1, draw.indexCount);
        out << std::format("world bounds ({}, {}, {}) - ({}, {}, {})\n\n", world.mins.x, world.mins.y, world.mins.z, world.maxs.x, world.maxs.y, world.maxs.z);

        if (vertexCount == 0)
        {
            out << "No vertices.\n";
            return;
        }

        const auto stride0 = draw.vertexDataSize0 / vertexCount;
        const auto stride1 = draw.vertexDataSize1 / vertexCount;
        out << "== Strides (bytes per vertex if the buffer holds exactly vertexCount vertices)\n";
        out << std::format(
            "vd0: {} remainder {}\nvd1: {} remainder {}\n\n", stride0, draw.vertexDataSize0 % vertexCount, stride1, draw.vertexDataSize1 % vertexCount);

        out << "== First vertices of vd0\n";
        for (auto i = 0u; i < SAMPLE_VERTEX_COUNT && stride0 > 0; i++)
            HexDumpVertex(out, reinterpret_cast<const uint8_t*>(draw.vd0.data), draw.vertexDataSize0, i * stride0, stride0);
        out << "\n== First vertices of vd1\n";
        for (auto i = 0u; i < SAMPLE_VERTEX_COUNT && stride1 > 0; i++)
            HexDumpVertex(out, reinterpret_cast<const uint8_t*>(draw.vd1.data), draw.vertexDataSize1, i * stride1, stride1);

        out << "\n== First surfaces\n";
        out << "index firstVertex vertexCount baseIndex triCount vdOffset0 vdOffset1 lightmap probe flags material\n";
        for (auto s = 0; s < world.surfaceCount && s < static_cast<int>(SAMPLE_SURFACE_COUNT); s++)
        {
            const auto& surface = world.dpvs.surfaces[s];
            const auto& tris = surface.tris;
            out << std::format("{} {} {} {} {} {} {} {} {} {:#04x} {}\n",
                               s,
                               tris.firstVertex,
                               tris.vertexCount,
                               tris.baseIndex,
                               tris.triCount,
                               tris.vertexDataOffset0,
                               tris.vertexDataOffset1,
                               static_cast<int>(surface.lightmapIndex),
                               static_cast<int>(surface.reflectionProbeIndex),
                               static_cast<unsigned char>(surface.flags),
                               MaterialName(surface.material));
            out << std::format("    bounds ({}, {}, {}) - ({}, {}, {})\n", tris.mins.x, tris.mins.y, tris.mins.z, tris.maxs.x, tris.maxs.y, tris.maxs.z);
        }

        // Are indices relative to the surface (max index < vertexCount) or global?
        auto relative = 0u, beyondSurface = 0u, outOfRange = 0u;
        for (auto s = 0; s < world.surfaceCount; s++)
        {
            const auto& tris = world.dpvs.surfaces[s].tris;
            const auto first = static_cast<int64_t>(tris.baseIndex);
            const auto count = static_cast<int64_t>(tris.triCount) * 3;
            if (first < 0 || first + count > draw.indexCount || !draw.indices)
            {
                outOfRange++;
                continue;
            }
            uint16_t maxIndex = 0;
            for (auto i = first; i < first + count; i++)
                maxIndex = std::max(maxIndex, draw.indices[i]);
            if (maxIndex < tris.vertexCount)
                relative++;
            else
                beyondSurface++;
        }
        out << "\n== Index ranges\n";
        out << std::format("surfaces whose max index < their vertexCount (relative indices): {}\n", relative);
        out << std::format("surfaces with larger indices: {}\nsurfaces whose index range is outside the buffer: {}\n", beyondSurface, outOfRange);

        // Where are positions? Try both base offsets and every 4 byte position inside the vertex.
        out << "\n== Position hypotheses (vertex inside its surface bounds)\n";
        out << "base                         posOffset  hits/tested\n";
        for (auto positionOffset = 0u; positionOffset + 12 <= stride0; positionOffset += 4)
        {
            const auto byFirstVertex = TestPositions(world,
                                                     stride0,
                                                     positionOffset,
                                                     [stride0](const srfTriangles_t& tris)
                                                     {
                                                         return static_cast<size_t>(tris.firstVertex) * stride0;
                                                     });
            const auto byDataOffset = TestPositions(world,
                                                    stride0,
                                                    positionOffset,
                                                    [](const srfTriangles_t& tris)
                                                    {
                                                        return static_cast<size_t>(tris.vertexDataOffset0);
                                                    });
            out << std::format("firstVertex * stride0       {:9}  {}/{}\n", positionOffset, byFirstVertex.hits, byFirstVertex.tested);
            out << std::format("vertexDataOffset0           {:9}  {}/{}\n", positionOffset, byDataOffset.hits, byDataOffset.tested);
        }

        out << "\n== First static models\n";
        for (auto i = 0u; i < world.dpvs.smodelCount && i < SAMPLE_SURFACE_COUNT && world.dpvs.smodelDrawInsts; i++)
        {
            const auto& inst = world.dpvs.smodelDrawInsts[i];
            out << std::format("{} {}\n", i, inst.model && inst.model->name ? inst.model->name : "<none>");
        }
    }
} // namespace

namespace gfx_world
{
    void ProbeDumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetGfxWorld::Type>& asset)
    {
        const auto* world = asset.Asset();
        con::info("gfxWorld {}: {} surfaces, {} vertices, {} indices", asset.m_name, world->surfaceCount, world->draw.vertexCount, world->draw.indexCount);

        const auto file = context.OpenAssetFile(std::format("{}.gfxworld_probe.txt", asset.m_name));
        if (!file)
            return;
        WriteProbe(*file, *world);
    }
} // namespace gfx_world
