#include "TextureManager.hpp"
#include"DE_Device.hpp"
#include"Texture.hpp"
#include"gpu/DE_UploadContext.hpp"



namespace de {
     std::shared_ptr<Texture> TextureManager::getTexture(std::string texturePath, UploadContext& upload){
        auto [it, inserted] = cache_.try_emplace(std::move(texturePath));
        if (!it->second) {
            it->second = std::make_shared<Texture>(it->first, device_, upload);
        }
        return it->second;
    }
}
