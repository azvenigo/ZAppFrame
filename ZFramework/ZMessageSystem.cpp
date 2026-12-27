#include "ZMessageSystem.h"
#include <algorithm>
#include "ZDebug.h"
#include "zhelpers/StringHelpers.h"

#ifdef _DEBUG
#define new new (_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

using namespace std;

static int32_t gTotalMessageCount = 0;

ZMessage::ZMessage()
{
    gTotalMessageCount++;
}

ZMessage::ZMessage(const ZMessage& rhs)
{
    gTotalMessageCount++;
    mKeyValueMap = rhs.mKeyValueMap;
    mType = rhs.mType;
}

ZMessage::~ZMessage()
{
    gTotalMessageCount--;
}

bool ZMessage::HasParam(const string& sKey) const
{
    return mKeyValueMap.find(sKey) != mKeyValueMap.end();
}

string ZMessage::GetParam(const string& sKey) const
{
    tKeyValueMap::const_iterator it = mKeyValueMap.find(sKey);
    if (it != mKeyValueMap.end())
    {
        return (*it).second;
    }

    ZASSERT_MESSAGE(false, string("Key \"" + sKey + "\" not found!").c_str());
    return "";
}

void ZMessage::SetParam(const string& sKey, const string& sVal)
{
    mKeyValueMap[sKey] = sVal;
}

void ZMessage::FromString(const string& sMessage)
{
    mKeyValueMap.clear();

    if (sMessage[0] == '{')
    {
        assert(sMessage[sMessage.length() - 1] == '}');
        string sParse(sMessage.substr(1, sMessage.length() - 2));  // strip the curlies

        SH::SplitToken(mType, sParse, ";");
        assert(mType[0] != '{');

        bool bDone = false;
        while (!bDone)
        {
            string sPair;
            SH::SplitToken(sPair, sParse, ";");
            if (!sPair.empty())
            {
                string sKey;
                SH::SplitToken(sKey, sPair, "=");
                ZASSERT_MESSAGE(!sKey.empty(), "Key is empty!");
                ZASSERT_MESSAGE(!sPair.empty(), "Value is empty!");
                if (sKey == "type")
                {
                    mType = sPair;
                    assert(mType[0] != '{');
                }
                else
                    mKeyValueMap[sKey] = SH::URL_Decode(sPair);  // sParse now contains the value
            }
            else
                bDone = true;
        }

        // the last key value pair
        if (!sParse.empty())
        {
            string sKey;
            SH::SplitToken(sKey, sParse, "=");
            ZASSERT_MESSAGE(!sKey.empty(), "Key is empty!");
            ZASSERT_MESSAGE(!sParse.empty(), "Value is empty!");
            if (sKey == "type")
            {
                mType = sParse;
                assert(mType[0] != '{');
            }
            else
                mKeyValueMap[sKey] = SH::URL_Decode(sParse);  // sParse now contains the value
        }
    }
    else
    {
        assert(sMessage.find(';') == string::npos);

        mType = sMessage;
    }
}

string ZMessage::ToString() const
{
    string sRaw("{" + mType + ";");

    tKeyValueMap::const_iterator it = mKeyValueMap.find("target");
    if (it != mKeyValueMap.end())
    {
        sRaw += "target=" + (*it).second + ";";
    }

    for (tKeyValueMap::const_iterator it = mKeyValueMap.begin(); it != mKeyValueMap.end(); it++)
    {
        sRaw += (*it).first + "=" + SH::URL_Encode((*it).second) + ";";
    }

    return sRaw.substr(0, sRaw.length() - 1) + "}";  // remove the final ';'
}

ZMessageSystem::ZMessageSystem()
{
    mnUniqueTargetNameCount = 0;
}

ZMessageSystem::~ZMessageSystem()
{
}

void ZMessageSystem::Process()
{
    // Handlers can post messages, so only those here on entry are processed.
    tMessageList messages;
    {
        const std::lock_guard<std::mutex> lock(mMessageQueueMutex);
        messages.swap(mMessageQueue);
    }

    for (auto& message : messages)
    {
        std::vector<IMessageTarget*> direct;    // called once the lock is let go
        {
            const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
            const auto Deliver = [&](IMessageTarget* pTarget)
            {
                ZASSERT(pTarget);
                if (pTarget->OnlyQueuesMessages())
                    pTarget->ReceiveMessage(message);
                else
                    direct.push_back(pTarget);
            };

            const string sTarget(message.GetTarget());
            if (!sTarget.empty())
            {
                const auto it = mNameToMessageTargetMap.find(sTarget);
                if (it != mNameToMessageTargetMap.end())
                {
                    assert(!message.mType.empty());
                    Deliver(it->second);
                }
            }
            else
            {
                // No target: sent to every listener of that type.
                const auto it = mMessageToMessageTargetsMap.find(message.GetType());
                if (it != mMessageToMessageTargetsMap.end())
                {
                    for (IMessageTarget* pTarget : it->second)
                        Deliver(pTarget);
                }
            }
        }

        for (IMessageTarget* pTarget : direct)
            pTarget->ReceiveMessage(message);
    }
}

void ZMessageSystem::AddNotification(const string& sMessageType, IMessageTarget* pTarget)
{
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    mMessageToMessageTargetsMap[sMessageType].insert(pTarget);
}

void ZMessageSystem::RemoveNotification(const string& sMessageType, IMessageTarget* pTarget)
{
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    const auto it = mMessageToMessageTargetsMap.find(sMessageType);
    if (it == mMessageToMessageTargetsMap.end())
        return;

    it->second.erase(pTarget);
    if (it->second.empty())
        mMessageToMessageTargetsMap.erase(it);
}

void ZMessageSystem::RemoveAllNotifications(IMessageTarget* pTarget)
{
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    for (auto it = mMessageToMessageTargetsMap.begin(); it != mMessageToMessageTargetsMap.end();)
    {
        it->second.erase(pTarget);
        if (it->second.empty())
            it = mMessageToMessageTargetsMap.erase(it);
        else
            ++it;
    }
}

void ZMessageSystem::RegisterTarget(IMessageTarget* pTarget)
{
    ZASSERT(pTarget);
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    ZASSERT_MESSAGE(IsRegistered(pTarget->GetTargetName()), string("Target \"" + pTarget->GetTargetName() + "\" already mapped!").c_str());

    static bool track = false;

    if (track)
    {
        string sName = pTarget->GetTargetName();
        ZDEBUG_OUT("Register: ", sName, "\n");
    }

    mNameToMessageTargetMap[pTarget->GetTargetName()] = pTarget;
}

void ZMessageSystem::UnregisterTarget(IMessageTarget* pTarget)
{
    ZASSERT(pTarget);
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    tNameToMessageTargetMap::iterator it = mNameToMessageTargetMap.find(pTarget->GetTargetName());
    if (it == mNameToMessageTargetMap.end())
        assert(false);
    else if (it->second == pTarget)         // not a newer one that has taken the name since
        mNameToMessageTargetMap.erase(it);
}

bool ZMessageSystem::IsRegistered(const std::string& sTargetName)
{
    const std::lock_guard<std::recursive_mutex> lock(mTargetsMutex);
    return mNameToMessageTargetMap.find(sTargetName) == mNameToMessageTargetMap.end();
}

void ZMessageSystem::Post(const std::string& sRawMessage)
{
    if (sRawMessage.empty())
        return;

    assert(sRawMessage[0] == '{' && sRawMessage[sRawMessage.length()-1] == '}');

    // several messages to parse
    size_t messageStart = 0;
    size_t messageEnd = SH::FindMatching(sRawMessage, messageStart);
    while (messageStart != string::npos && messageEnd != string::npos)
    {
        string s(sRawMessage.substr(messageStart, messageEnd - messageStart + 1));

        mMessageQueueMutex.lock();
        mMessageQueue.push_back(std::move(ZMessage(s)));
        mMessageQueueMutex.unlock();

        messageStart = messageEnd;

        messageStart = sRawMessage.find('{', messageStart + 1);
        messageEnd = SH::FindMatching(sRawMessage, messageStart);
    }
}

void ZMessageSystem::Post(const ZMessage& msg)
{
    const std::lock_guard<std::mutex> lock(mMessageQueueMutex);
    mMessageQueue.push_back(std::move(msg));
}

string ZMessageSystem::GenerateUniqueTargetName()
{
    return "target_" + SH::FromInt(mnUniqueTargetNameCount++);
}
