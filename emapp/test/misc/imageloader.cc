/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Accessory.h"
#include "emapp/ImageLoader.h"
#include "emapp/StringUtils.h"
#include "emapp/private/CommonInclude.h"

#include <dirent.h>

using namespace nanoem;
using namespace test;

namespace {

static bool
loadAPNG(const char *filename, Error &error)
{
    FileReaderScope scope(nullptr);
    bool loaded = false;
    error = Error();
    if (scope.open(URI::createFromFilePath(filename), error)) {
        auto apng = ImageLoader::decodeAPNG(scope.reader(), error);
        loaded = apng != nullptr;
        nanoem_delete(apng);
    }
    return loaded && !error.hasReason();
}

} /* namespace anonymous */

TEST_CASE("imageloader_diffuse_mipmaps_require_both_image_and_project_flags", "[emapp][effect]")
{
    TestScope scope;
    for (int mode = 0; mode < 4; ++mode) {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setMipmapEnabled((mode & 1) != 0);
        Accessory *accessory = project->createAccessory();
        const char mesh[] = "xof 0303txt 0032\nMesh plane {\n3;\n0;0;0;,\n1;0;0;,\n0;1;0;;\n1;\n3;0,1,2;;\n"
                            "MeshMaterialList {\n1;\n1;\n0;\nMaterial {\n1;1;1;1;;\n1;\n0;0;0;;\n0;0;0;;\n"
                            "TextureFilename {\n\"test.tga\";\n}\n}\n}\n}\n";
        Error error;
        REQUIRE(accessory->load(reinterpret_cast<const nanoem_u8_t *>(mesh), sizeof(mesh) - 1, error));
        accessory->upload();
        project->addAccessory(accessory);
        // Uncompressed 4 x 2, 24-bit TGA. The last level must survive release of the temporary upload data.
        ByteArray bytes(18 + 4 * 2 * 3, 0);
        bytes[2] = 2;
        bytes[12] = 4;
        bytes[14] = 2;
        bytes[16] = 24;
        for (size_t i = 18; i < bytes.size(); i++) {
            bytes[i] = 100;
        }
        const int flags = (mode & 2) ? ImageLoader::kFlagsEnableMipmap : 0;
        IImageView *image =
            project->sharedImageLoader()->decode(bytes, "test.tga", accessory, SG_WRAP_REPEAT, flags, error);
        REQUIRE_FALSE(error.hasReason());
        REQUIRE(image);
        const sg_image_desc desc = image->description();
        CHECK(desc.width == 4);
        CHECK(desc.height == 2);
        if (mode == 3) {
            REQUIRE(desc.num_mipmaps == 3);
            CHECK(desc.min_filter == SG_FILTER_LINEAR_MIPMAP_LINEAR);
            REQUIRE(image->mipmapData(1)->size() == 4);
            CHECK(desc.data.subimage[0][2].ptr == image->mipmapData(1)->data());
            CHECK((*image->mipmapData(1))[0] == 100);
        }
        else {
            CHECK(desc.num_mipmaps <= 1);
            CHECK(desc.min_filter == SG_FILTER_LINEAR);
            CHECK(image->mipmapData(0)->empty());
        }
    }
}

// based on https://philip.html5.org/tests/apng/tests.html
TEST_CASE("imageloader_apng", "[emapp][misc]")
{
    Error error;
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/000.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/001.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/002.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/003.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/004.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/005.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/006.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/007.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/008.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/009.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/010.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/011.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/012.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/013.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/014.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/015.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/016.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/017.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/018.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/019.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/020.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/021.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/022.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/023.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/024.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/025.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/026.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/027.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/028.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/029.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/030.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/031.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/032.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/033.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/034.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/035.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/036.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/037.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/038.png", error));
    // Invalid APNG images
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/039.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/040.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/041.png", error));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/042.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Frame count (1 != 0) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/043.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Empty image sequence"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/044.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Empty image sequence"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/045.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Empty animation control"));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/046.png", error));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/047.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Frame count (1 != 2) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/048.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Frame count (3 != 2) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/049.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Frame count (4 != 2) doesn't match"));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/050.png", error));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/051.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (0 != 1) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/052.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (3 != 4) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/053.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (3 != 2) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/054.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (4 != 3) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/055.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (3 != 4) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/056.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (3 != 4) doesn't match"));
    CHECK_FALSE(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/057.png", error));
    CHECK_THAT(error.reasonConstString(), Catch::Equals("APNG: Incorrect sequence number (1 != 0) doesn't match"));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/058.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/059.png", error));
    CHECK(loadAPNG(NANOEM_TEST_FIXTURE_PATH "/apngs/060.png", error));
}

#if defined(NANOEM_TEST_DXTEXMEDIA_PATH)

namespace {

class DDSFileURIGenerator : public Catch::Generators::IGenerator<URI> {
public:
    static bool isFailureExpected(const URI &fileURI) noexcept;

    DDSFileURIGenerator();
    ~DDSFileURIGenerator();

    const URI &get() const override;
    bool next() override;

private:
    DIR *m_dir = nullptr;
    URI m_fileURI;
};

bool
DDSFileURIGenerator::isFailureExpected(const URI &fileURI) noexcept
{
    return StringUtils::equals(fileURI.lastPathComponentConstString(), "texture0.dds");
}

DDSFileURIGenerator::DDSFileURIGenerator()
    : m_dir(::opendir(NANOEM_TEST_DXTEXMEDIA_PATH))
{
    next();
}

DDSFileURIGenerator::~DDSFileURIGenerator()
{
    ::closedir(m_dir);
}

const URI &
DDSFileURIGenerator::get() const
{
    return m_fileURI;
}

bool
DDSFileURIGenerator::next()
{
    const dirent *cursor = ::readdir(m_dir);
    bool hasNext = cursor != nullptr;
    if (hasNext) {
        String ddsFilePath(NANOEM_TEST_DXTEXMEDIA_PATH);
        ddsFilePath.append("/");
        ddsFilePath.append(cursor->d_name);
        m_fileURI = URI::createFromFilePath(ddsFilePath);
        if (!StringUtils::equalsIgnoreCase(m_fileURI.pathExtension().c_str(), "dds")) {
            hasNext = next();
        }
    }
    return hasNext;
}

} /* namespace anonoymous */

TEST_CASE("imageloader_dds", "[emapp][misc]")
{
    Error error;
    FileReaderScope scope(nullptr);
    const URI fileURI = GENERATE(Catch::Generators::take(UINT32_MAX,
        Catch::Generators::GeneratorWrapper<URI>(Catch::Generators::pf::make_unique<DDSFileURIGenerator>())));
    scope.open(fileURI, error);
    image::DDS *dds = ImageLoader::decodeDDS(scope.reader(), error);
    if (strstr(error.reasonConstString(), "Unsupported texture format") == 0) {
        if (DDSFileURIGenerator::isFailureExpected(fileURI)) {
            CHECK_FALSE(dds != nullptr);
        }
        else {
            CHECK(dds != nullptr);
        }
    }
    nanoem_delete(dds);
}
#endif /* NANOEM_TEST_DXTEXMEDIA_PATH */
