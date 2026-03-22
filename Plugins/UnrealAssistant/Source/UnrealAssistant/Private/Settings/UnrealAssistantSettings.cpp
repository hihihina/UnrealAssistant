#include "Settings/UnrealAssistantSettings.h"

#define LOCTEXT_NAMESPACE "UnrealAssistantSettings"

FName UUnrealAssistantSettings::GetCategoryName() const
{
	return TEXT("Plugins");
}

#if WITH_EDITOR
FText UUnrealAssistantSettings::GetSectionText() const
{
	return LOCTEXT("SectionText", "UnrealAssistant");
}

FText UUnrealAssistantSettings::GetSectionDescription() const
{
	return LOCTEXT("SectionDescription", "Settings for the local UnrealAssistant machine interface.");
}
#endif

#undef LOCTEXT_NAMESPACE
