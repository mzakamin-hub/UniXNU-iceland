// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// iceland audio (KERNWA #7): the pure part of the fixed IOAudio2 data-source control, kept apart from the
// IOKit code so the host test (build/runs/nmup11/kernwa/hosttest/t-datasource.cpp) builds this very file.
// The including file provides uint32_t. Templated on the collection types (the OS* classes in the kernel,
// stand-ins on the host), as IcelandAudioVolume.h is apart from its engine.
//
// Adapted from yzddmr6/onepluspad-2pro-macos PR202 c96b2b992 (BSD-2-Clause-Patent,
// drivers/soc/audio/PianoAudio/AudioDataSource.h + tests/data_source.cpp), re-pointed at our
// IcelandAudioDevice: there piano_audio_control_scope()/PIANO_AUDIO_CONTROL_ELEMENT_MAIN come from their
// AudioControl.h; here the scope is computed inline ('inpt'/'outp', the values makeControl already uses
// for 'outp') and the main element is 0. Schema citations are PR202's, from its PR body:
//   Apple SDK 27.2 AudioHardware.h:1112-1126, AudioHardwareBase.h:1360-1361 (kAudioSelectorControlClassID
//   'slct', kAudioDataSourceControlClassID 'dsrc'), :1390-1392 (kAudioSelectorControlPropertyCurrentItem
//   'scci', AvailableItems 'scai', ItemName 'scin'), IOAudioTypes.h:401,406
//   (kIOAudioSelectorControlSelectionValueInternalSpeaker 'ispk', InternalMicrophone 'imic' - the ids below).
//   Stock 26C5035r: ASDTIOA2SelectorControl propertySelectorInfo (0x23af3bbfc) identifies scci/scai/scin;
//   CoreAudio HALS_IOA2UCDevice::CopySelectorControlInfo_SelectorMap (0x1a444aab4) reads "selectors" as an
//   array; HALS_IOA2Control::GetPropertyData reads an item's "value" and "name" (0x1a4718018, 0x1a4718368,
//   0x1a4718398). DictationServices (stock): SOAudioInputDevice::isInternalMicrophone compares the current
//   source with 'imic' (0x1d1ef1b94); SOAudioSource::suitabilityScore's 'imic' branch (0x1d1ef0c88) is base
//   100 with the lid open, the threshold in siriInputDevice (0x1d1f05c28), default input +1 (0x1d1ef0e38) -
//   unslid arm64e addresses as cited there. PR202's host round-trip of these dictionaries through the stock
//   ASDT factory gave internal=true, score 101 on their driver; PR202 itself was explicitly unbooted, and
//   that caveat is inherited here (device proof is owed, see kernwa STATUS).
//
// Each built-in endpoint has one fixed route (the microphone is its internal mic, the speaker its internal
// speakers), so the control is read-only and publishes the same value from the device and from each client
// copy (publish() rebuilds it from controls()). No mutable state, no write path: IcelandAudioDevice refuses
// SetControlValue for control ID 3, as it refuses every ID but volume(1)/mute(2), and "read only" is true.
#ifndef ICELAND_AUDIO_DATA_SOURCE_H
#define ICELAND_AUDIO_DATA_SOURCE_H

namespace iceaud {

template <class Dictionary, class Number, class String, class Array, class Boolean, class SetNumber>
static void
addDataSource(Array *controls, uint32_t id, bool input, Boolean *readOnly, SetNumber number)
{
	// IOAudioTypes.h: kIOAudioSelectorControlSelectionValueInternal{Microphone,Speaker}.
	const uint32_t source = input ? 0x696d6963U : 0x6973706bU; // 'imic', 'ispk'
	// AudioHardwareBase.h: kAudioSelectorControlProperty{CurrentItem,AvailableItems,ItemName}.
	const uint32_t properties[] = { 0x73636369U, 0x73636169U, 0x7363696eU }; // 'scci', 'scai', 'scin'
	Dictionary *control = Dictionary::withCapacity(9);
	Dictionary *item = Dictionary::withCapacity(2);
	String *name = String::withCString(input ? "Internal Microphone" : "Internal Speakers");
	Array *items = Array::withCapacity(1);
	Array *selectors = Array::withCapacity(3);
	bool ok = control && item && name && items && selectors;
	for (uint32_t property : properties) {
		if (!ok) {
			break;
		}
		Number *n = Number::withNumber(property, 32);
		ok = n && selectors->setObject(n);
		if (n) {
			n->release();
		}
	}
	if (ok && number(control, "control ID", id) &&
	    number(control, "base class", 0x736c6374U) && // AudioHardwareBase.h: kAudioSelectorControlClassID 'slct'
	    number(control, "class", 0x64737263U) &&      // kAudioDataSourceControlClassID 'dsrc'
	    number(control, "scope", input ? 0x696e7074U : 0x6f757470U) && // 'inpt' / 'outp'
	    number(control, "element", 0) &&              // the main element, as in makeControl
	    control->setObject("read only", readOnly) && number(control, "value", source) &&
	    control->setObject("property selectors", selectors) &&
	    number(item, "value", source) && item->setObject("name", name) &&
	    items->setObject(item) && control->setObject("selectors", items)) {
		controls->setObject(control);
	}
	if (selectors) {
		selectors->release();
	}
	if (items) {
		items->release();
	}
	if (name) {
		name->release();
	}
	if (item) {
		item->release();
	}
	if (control) {
		control->release();
	}
}

} // namespace iceaud

#endif // ICELAND_AUDIO_DATA_SOURCE_H
